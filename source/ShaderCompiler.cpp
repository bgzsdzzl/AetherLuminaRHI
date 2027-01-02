// Copyright (c) 2026 bgzsdzzl
// Runtime shader compilation + hot-reload implementation.
#include "aether_lumina_rhi/ShaderCompiler.h"
#include "aether_lumina_rhi/ALSL.h"
#include "aether_lumina_rhi/Device.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>

#if !defined(_WIN32)
#include <sys/wait.h>
#include <unistd.h>
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace aether_lumina_rhi {
namespace {

std::string readTextFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::filesystem::file_time_type lastWriteTime(const std::filesystem::path& path) {
    std::error_code ec;
    auto t = std::filesystem::last_write_time(path, ec);
    return ec ? std::filesystem::file_time_type{} : t;
}

std::string escapeArg(const std::string& arg) {
    std::string out;
    out.reserve(arg.size() + 2);
#if defined(_WIN32)
    bool needsQuote = arg.find(' ') != std::string::npos ||
                      arg.find('"') != std::string::npos ||
                      arg.empty();
    if (needsQuote) out.push_back('"');
    for (char c : arg) {
        if (c == '"') out.push_back('"');
        out.push_back(c);
    }
    if (needsQuote) out.push_back('"');
#else
    out = arg;
#endif
    return out;
}

#if defined(_WIN32)
// Run a compiler executable, letting it write directly to the console so
// diagnostics are visible. Returns the process exit code (0 = success).
int runProcessWin32(const std::string& app, const std::string& args,
                    const std::string& workingDir) {
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    PROCESS_INFORMATION pi{};
    std::string cmdLine = "\"" + app + "\" " + args;
    BOOL created = CreateProcessA(nullptr, cmdLine.data(), nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW, nullptr,
                                  workingDir.empty() ? nullptr : workingDir.c_str(),
                                  &si, &pi);
    if (!created) return -1;
    CloseHandle(pi.hThread);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}
#else
// Run a compiler executable under /bin/sh, capturing stdout/stderr into out.
// Returns the process exit code (0 = success).
int runProcessUnix(const std::string& cmdLine, const std::string& workingDir,
                   std::string& out) {
    out.clear();
    int pipefd[2];
    if (pipe(pipefd) != 0) return -1;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    if (pid == 0) {
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        if (!workingDir.empty()) {
            [[maybe_unused]] const int changed = chdir(workingDir.c_str());
        }
        execl("/bin/sh", "sh", "-c", cmdLine.c_str(), (char*)nullptr);
        _exit(127);
    }
    close(pipefd[1]);
    char buffer[4096];
    ssize_t n;
    while ((n = read(pipefd[0], buffer, sizeof(buffer))) > 0)
        out.append(buffer, static_cast<size_t>(n));
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}
#endif

// ---------------------------------------------------------------------------
// Process-based compiler backend (glslangValidator / dxc executables)
// ---------------------------------------------------------------------------
class ProcessShaderCompiler final : public IShaderCompiler {
public:
    ProcessShaderCompiler(ShaderLanguage language, ShaderTarget target)
        : language_(language), target_(target),
          effectiveLanguage_(language == ShaderLanguage::ALS
                                 ? (target == ShaderTarget::SPIRV
                                        ? ShaderLanguage::GLSL
                                        : ShaderLanguage::HLSL)
                                 : language) {
        if (effectiveLanguage_ == ShaderLanguage::GLSL &&
            target_ == ShaderTarget::SPIRV) {
            compiler_ = findExecutable({"glslangValidator", "glslang"});
        } else {
            compiler_ = findExecutable({"dxc"});
        }
    }

    bool available() const noexcept override { return !compiler_.empty(); }

    Expected<std::vector<uint8_t>> compile(const ShaderCompileDesc& desc,
                                           std::string& outLog) noexcept override {
        outLog.clear();
        if (!desc.source && !desc.filePath) {
            outLog = "no shader source provided";
            return unexpected(Error::InvalidArgument);
        }
        // GLSL -> DXIL is not supported by either backend.
        if (effectiveLanguage_ == ShaderLanguage::GLSL && target_ == ShaderTarget::DXIL) {
            outLog = "GLSL to DXIL compilation is not supported";
            return unexpected(Error::NotSupported);
        }
        // HLSL -> SPIR-V / DXIL requires dxc.
        if (effectiveLanguage_ == ShaderLanguage::HLSL && compiler_.empty()) {
            outLog = "dxc executable not found";
            return unexpected(Error::NotSupported);
        }

        std::string translated;
        const char* sourceData = desc.source;
        size_t sourceSize = desc.sourceSize;
        if (language_ == ShaderLanguage::ALS) {
            std::string alsSource;
            if (desc.source) {
                alsSource.assign(desc.source, desc.sourceSize);
            } else {
                alsSource = readTextFile(desc.filePath);
            }
            if (alsSource.empty()) {
                outLog = "empty ALSL source";
                return unexpected(Error::InvalidArgument);
            }
            std::string definePrefix = desc.definePrefix ? desc.definePrefix : "";
            if (!definePrefix.empty() && definePrefix.back() != '\n') definePrefix += '\n';
            const std::string fullSource = definePrefix + alsSource;
            std::string log;
            translated = alslTranslate(
                fullSource.c_str(), fullSource.size(),
                target_ == ShaderTarget::SPIRV ? ALSLTarget::GLSL_VULKAN
                                               : ALSLTarget::HLSL,
                desc.stage, desc.entryPoint, log);
            if (translated.empty()) {
                outLog = "ALSL translation failed: " + log;
                return unexpected(Error::ShaderCompilationFailed);
            }
            sourceData = translated.c_str();
            sourceSize = translated.size();
        }

        // Write source to a temp file if we only have a buffer.
        std::filesystem::path sourcePath;
        bool tempFile = false;
        if (sourceData) {
            const char* ext = ".hlsl";
            if (target_ == ShaderTarget::SPIRV &&
                effectiveLanguage_ == ShaderLanguage::GLSL) {
                switch (desc.stage) {
                    case ShaderStage::Vertex: ext = ".vert"; break;
                    case ShaderStage::Fragment: ext = ".frag"; break;
                    case ShaderStage::Compute: ext = ".comp"; break;
                    case ShaderStage::RayGeneration: ext = ".rgen"; break;
                    case ShaderStage::Miss: ext = ".rmiss"; break;
                    case ShaderStage::ClosestHit: ext = ".rchit"; break;
                    default: ext = ".vert"; break;
                }
            }
            {
                std::string name = "rhi_shader_" +
                                   std::to_string(std::hash<std::string>{}(
                                       std::string(sourceData, sourceSize))) + ext;
                sourcePath = std::filesystem::temp_directory_path() / name;
            }
            std::ofstream out(sourcePath, std::ios::binary);
            out.write(sourceData, static_cast<std::streamsize>(sourceSize));
            out.close();
            tempFile = true;
        } else {
            sourcePath = desc.filePath;
        }

        std::string ext = target_ == ShaderTarget::SPIRV ? ".spv" : ".dxil";
        std::filesystem::path outPath = std::filesystem::temp_directory_path() /
                                        ("rhi_out_" +
                                         std::to_string(std::hash<std::string>{}(sourcePath.string())) +
                                         ext);

        std::string args = buildArgs(desc, sourcePath, outPath);
        if (args.empty()) {
            outLog = "no compiler arguments for this language/target combination";
            return unexpected(Error::NotSupported);
        }
#if defined(_WIN32)
        int code = runProcessWin32(compiler_, args, sourcePath.parent_path().string());
#else
        std::string output;
        int code = runProcessUnix(args, sourcePath.parent_path().string(), output);
        outLog = output;
#endif

        std::vector<uint8_t> spirv;
        {
            std::ifstream bin(outPath, std::ios::binary);
            if (bin) {
                spirv = {std::istreambuf_iterator<char>(bin), std::istreambuf_iterator<char>()};
            }
        }  // Close the input handle before removing the file (required on Windows).

        std::error_code ec;
        if (tempFile) std::filesystem::remove(sourcePath, ec);
        std::filesystem::remove(outPath, ec);

        if (code != 0) {
            outLog = compiler_ + " " + args +
                     "\ncompiler exited with code " + std::to_string(code);
            return unexpected(Error::ShaderCompilationFailed);
        }
        if (spirv.empty()) {
            outLog = compiler_ + " " + args + "\ncompilation produced no output";
            return unexpected(Error::ShaderCompilationFailed);
        }

        return spirv;
    }

    // File watching is not implemented for the shader-object backend; callers
    // may poll manually or implement a wrapper on top.
    uint64_t watchFile(const std::filesystem::path&, ReloadFn) noexcept override { return ~0ull; }
    void unwatch(uint64_t) noexcept override {}
    void poll() noexcept override {}

private:
    static std::string findExecutable(std::initializer_list<const char*> names) {
        for (const char* name : names) {
            std::string path = which(name);
            if (!path.empty()) return path;
        }
        return {};
    }
    static std::string which(const char* name) {
#if defined(_WIN32)
        char sdk[MAX_PATH * 2]{};
        if (const DWORD len = GetEnvironmentVariableA("VULKAN_SDK", sdk, MAX_PATH * 2); len > 0) {
            std::string cand = std::string(sdk) + "\\Bin\\" + name + ".exe";
            DWORD attr = GetFileAttributesA(cand.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES) return cand;
            cand = std::string(sdk) + "\\Bin\\" + name;
            attr = GetFileAttributesA(cand.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES) return cand;
        }
        DWORD len = SearchPathA(nullptr, name, nullptr, 0, nullptr, nullptr);
        if (len == 0) return {};
        std::string path(len, '\0');
        SearchPathA(nullptr, name, nullptr, static_cast<DWORD>(path.size()), path.data(), nullptr);
        return path;
#else
        std::string cmd = std::string("command -v ") + name;
        FILE* pipe = popen(cmd.c_str(), "r");
        if (!pipe) return {};
        char buffer[512];
        std::string result;
        while (fgets(buffer, sizeof(buffer), pipe)) result += buffer;
        pclose(pipe);
        if (!result.empty() && result.back() == '\n') result.pop_back();
        return result;
#endif
    }

    std::string buildArgs(const ShaderCompileDesc& desc, const std::filesystem::path& source,
                          const std::filesystem::path& output) const {
        std::ostringstream os;
        const char* profile = "vs_6_1";
        switch (desc.stage) {
            case ShaderStage::Vertex: profile = "vs_6_1"; break;
            case ShaderStage::Fragment: profile = "ps_6_1"; break;
            case ShaderStage::Compute: profile = "cs_6_1"; break;
            case ShaderStage::RayGeneration:
            case ShaderStage::Miss:
            case ShaderStage::ClosestHit:
            case ShaderStage::AnyHit:
            case ShaderStage::Intersection:
            case ShaderStage::Callable: profile = "lib_6_3"; break;
            default: profile = "vs_6_1"; break;
        }
        const char* entry = desc.entryPoint ? desc.entryPoint : "main";

        if (effectiveLanguage_ == ShaderLanguage::GLSL && target_ == ShaderTarget::SPIRV) {
            const char* stage = "vert";
            switch (desc.stage) {
                case ShaderStage::Vertex: stage = "vert"; break;
                case ShaderStage::Fragment: stage = "frag"; break;
                case ShaderStage::Compute: stage = "comp"; break;
                case ShaderStage::RayGeneration: stage = "rgen"; break;
                case ShaderStage::Miss: stage = "rmiss"; break;
                case ShaderStage::ClosestHit: stage = "rchit"; break;
                case ShaderStage::AnyHit: stage = "rahit"; break;
                case ShaderStage::Intersection: stage = "rint"; break;
                case ShaderStage::Callable: stage = "rcall"; break;
                default: stage = "vert"; break;
            }
            const bool rayTracingStage = desc.stage >= ShaderStage::RayGeneration;
            os << "-V --target-env " << (rayTracingStage ? "vulkan1.2" : "vulkan1.1")
               << " -S " << stage << " -e " << entry << " -o "
               << escapeArg(output.string()) << " " << escapeArg(source.string());
        } else if (effectiveLanguage_ == ShaderLanguage::HLSL && target_ == ShaderTarget::SPIRV) {
            // dxc -T <profile> -E <entry> -spirv -Fo <out> <in>
            os << "-T " << profile << " -E " << entry << " -spirv -Fo "
               << escapeArg(output.string()) << " " << escapeArg(source.string());
        } else if (effectiveLanguage_ == ShaderLanguage::HLSL && target_ == ShaderTarget::DXIL) {
            // dxc -T <profile> -E <entry> -Fo <out> <in>
            os << "-T " << profile << " -E " << entry << " -Fo "
               << escapeArg(output.string()) << " " << escapeArg(source.string());
        } else {
            return {};
        }
        return os.str();
    }

    ShaderLanguage language_;
    ShaderTarget target_;
    ShaderLanguage effectiveLanguage_;
    std::string compiler_;
    struct Watch { std::filesystem::path path; ReloadFn callback; std::filesystem::file_time_type lastTime; };
    std::unordered_map<uint64_t, Watch> watches_;
    std::mutex mutex_;
};

}  // namespace

Expected<std::unique_ptr<IShaderCompiler>> IShaderCompiler::create(ShaderLanguage language,
                                                                   ShaderTarget target) noexcept {
    if (language == ShaderLanguage::SPIRV || language == ShaderLanguage::DXIL) {
        // Bytecode stages are consumed by devices/pipelines, not compiled here.
        return unexpected(Error::InvalidArgument);
    }
    auto compiler = std::make_unique<ProcessShaderCompiler>(language, target);
    if (!compiler->available()) return unexpected(Error::NotSupported);
    return std::unique_ptr<IShaderCompiler>(std::move(compiler));
}

// ---------------------------------------------------------------------------
// HotShader
// ---------------------------------------------------------------------------
HotShader::HotShader(IDevice* device, IShaderCompiler* compiler, ShaderCompileDesc desc)
    : desc_(desc), compiler_(compiler) {
    if (!device || !compiler_) return;
    if (desc_.source && desc_.sourceSize) {
        source_.assign(desc_.source, desc_.sourceSize);
    } else if (desc_.filePath) {
        source_ = readTextFile(desc_.filePath);
        lastWriteTime_ = lastWriteTime(desc_.filePath);
    }
    if (source_.empty()) return;
    desc_.source = source_.c_str();
    desc_.sourceSize = source_.size();
    std::string compileLog;
    auto result = compiler_->compile(desc_, compileLog);
    if (result) {
        ShaderDesc sd{};
        sd.code = result.value().data();
        sd.codeSize = result.value().size();
        sd.stage = desc_.stage;
        sd.entryPoint = desc_.entryPoint;
        shader_ = device->createShader(sd).valueOr(nullptr);
    }
}
HotShader::~HotShader() {
    if (watchId_ != ~0ull && compiler_) compiler_->unwatch(watchId_);
}
HotShader::HotShader(HotShader&& other) noexcept
    : desc_(std::move(other.desc_)), compiler_(other.compiler_), shader_(std::move(other.shader_)),
      source_(std::move(other.source_)), watchId_(other.watchId_), dirty_(other.dirty_),
      lastWriteTime_(other.lastWriteTime_) {
    other.watchId_ = ~0ull;
}
HotShader& HotShader::operator=(HotShader&& other) noexcept {
    if (this != &other) {
        desc_ = std::move(other.desc_);
        compiler_ = other.compiler_;
        shader_ = std::move(other.shader_);
        source_ = std::move(other.source_);
        watchId_ = other.watchId_;
        dirty_ = other.dirty_;
        lastWriteTime_ = other.lastWriteTime_;
        other.watchId_ = ~0ull;
    }
    return *this;
}

Expected<bool> HotShader::reload(IDevice* device) noexcept {
    if (!compiler_) return unexpected(Error::NotSupported);
    if (desc_.filePath) {
        source_ = readTextFile(desc_.filePath);
        lastWriteTime_ = lastWriteTime(desc_.filePath);
        if (source_.empty()) {
            return unexpected(Error::InvalidArgument);
        }
        desc_.source = source_.c_str();
        desc_.sourceSize = source_.size();
    }
    std::string log;
    auto result = compiler_->compile(desc_, log);
    if (!result) return unexpected(Error::ShaderCompilationFailed);
    ShaderDesc sd{};
    sd.code = result.value().data();
    sd.codeSize = result.value().size();
    sd.stage = desc_.stage;
    sd.entryPoint = desc_.entryPoint;
    shader_ = device->createShader(sd).valueOr(nullptr);
    dirty_ = false;
    return true;
}

}  // namespace aether_lumina_rhi

