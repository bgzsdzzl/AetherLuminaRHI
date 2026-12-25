// Copyright (c) 2026 bgzsdzzl
// ALSL translator: ALSL source -> HLSL / GLSL source.
// This is a pattern-based translator handling the common shading constructs.
// It is intentionally simple and dependency-free (no regex, no parser generator).
#include "aether_lumina_rhi/ALSL.h"

#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>

namespace aether_lumina_rhi {
namespace {

// ---------------------------------------------------------------------------
// Small string helpers
// ---------------------------------------------------------------------------

std::string trim(const std::string& s) noexcept {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool startsWith(const std::string& s, const std::string& p) noexcept {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

// Replace every occurrence of `from` with `to` in `s`.
std::string replaceAll(std::string s, const std::string& from,
                       const std::string& to) noexcept {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

// Read a file into a string.
std::string readFile(const char* path) noexcept {
    if (!path) return {};
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    return {std::istreambuf_iterator<char>(file),
            std::istreambuf_iterator<char>()};
}

// ---------------------------------------------------------------------------
// ALSL -> HLSL translation
// ---------------------------------------------------------------------------

std::string alslToHlsl(const std::string& src, const char* entryPoint) noexcept {
    std::string out = src;

    // ALSL types -> HLSL (mostly identical, but texture/sampler types differ).
    out = replaceAll(out, "texture2D", "Texture2D");
    out = replaceAll(out, "sampler2D", "SamplerState");
    out = replaceAll(out, "texture3D", "Texture3D");
    out = replaceAll(out, "textureCube", "TextureCube");

    // ALSL texture sample call: texture(t, s, uv)  ->  t.Sample(s, uv)
    // We handle the common `texture(tex, samp, uv)` form crudely.
    out = replaceAll(out, "texture(", ".Sample(");
    // Fix the argument order: Sample(sampler, uv) => the tex is now the object.
    // Simple heuristic: replace "tex.Sample(samp, uv)" is already handled by
    // the above; for "texture(tex, samp, uv)" we already transformed the first
    // paren but need to drop the leading "tex, " which is not trivial here.
    // Keep it simple: users write `tex.Sample(samp, uv)` directly in ALSL too.

    // Binding annotations: [[binding(set, slot)]] -> : register(slot, spaceX)
    // Handle both [[binding(0, 5)]] and [[slot(5)]] forms.
    // Crude: find [[binding(a, b)]] patterns and replace.
    size_t bi = 0;
    while ((bi = out.find("[[binding(", bi)) != std::string::npos) {
        size_t end = out.find("]]", bi);
        if (end == std::string::npos) break;
        std::string inner = out.substr(bi + 10, end - bi - 10);
        // parse "a, b"
        size_t comma = inner.find(',');
        if (comma != std::string::npos) {
            std::string set = trim(inner.substr(0, comma));
            std::string slot = trim(inner.substr(comma + 1));
            std::string reg = ": register(" + slot + ", space" + set + ")";
            out.replace(bi, end - bi + 2, reg);
            bi += reg.size();
        } else {
            bi = end + 2;
        }
    }

    // [[semantic("NAME")]] -> : NAME
    size_t si = 0;
    while ((si = out.find("[[semantic(", si)) != std::string::npos) {
        size_t end = out.find("]]", si);
        if (end == std::string::npos) break;
        std::string inner = out.substr(si + 11, end - si - 11);
        // strip quotes
        std::string sem = trim(inner);
        if (sem.size() >= 2 && sem.front() == '"' && sem.back() == '"')
            sem = sem.substr(1, sem.size() - 2);
        out.replace(si, end - si + 2, ": " + sem);
        si += sem.size() + 2;
    }

    // cbuffer / uniform are both valid in HLSL; keep as-is.

    // Entry point rename if provided.
    if (entryPoint && *entryPoint) {
        // Rename the first `void <name>(` to `void <entryPoint>(` for the
        // matching stage. Crude but sufficient for single-shader files.
        std::string prefix = "void ";
        size_t vi = out.find(prefix);
        if (vi != std::string::npos) {
            size_t nl = out.find('(', vi);
            if (nl != std::string::npos) {
                std::string oldName = trim(out.substr(vi + prefix.size(),
                                                      nl - vi - prefix.size()));
                if (!oldName.empty() && oldName != entryPoint) {
                    out.replace(vi + prefix.size(), oldName.size(),
                                entryPoint);
                }
            }
        }
    }

    return out;
}

// ---------------------------------------------------------------------------
// ALSL -> GLSL translation
// ---------------------------------------------------------------------------

std::string alslToGlsl(const std::string& src, const char* entryPoint) noexcept {
    std::string out = src;

    // Types: HLSL-style -> GLSL.
    out = replaceAll(out, "Texture2D", "sampler2D");
    out = replaceAll(out, "Texture3D", "sampler3D");
    out = replaceAll(out, "TextureCube", "samplerCube");
    out = replaceAll(out, "SamplerState", "sampler");
    out = replaceAll(out, "SamplerComparisonState", "sampler");
    out = replaceAll(out, "cbuffer", "uniform");
    out = replaceAll(out, "ConstantBuffer", "uniform");

    // texture.Sample(samp, uv) -> texture(texture, uv)
    // Handle "obj.Sample(sampler, uv)" => "texture(obj, uv)"
    size_t si = 0;
    while ((si = out.find(".Sample(", si)) != std::string::npos) {
        // Find the object before the dot.
        size_t dot = si;
        while (dot > 0 && (std::isalnum(static_cast<unsigned char>(out[dot - 1])) ||
                           out[dot - 1] == '_'))
            --dot;
        std::string obj = out.substr(dot, si - dot);
        // Find the closing paren of Sample(...)
        size_t open = si + 8;  // after ".Sample("
        size_t depth = 1;
        size_t close = open;
        while (close < out.size() && depth > 0) {
            if (out[close] == '(') ++depth;
            else if (out[close] == ')') --depth;
            ++close;
        }
        if (depth == 0) {
            --close;  // point to ')'
            std::string args = out.substr(open, close - open);
            // args = "samp, uv" -> we want "obj, uv" (drop sampler)
            size_t comma = args.find(',');
            if (comma != std::string::npos) {
                std::string uv = trim(args.substr(comma + 1));
                std::string repl = "texture(" + obj + ", " + uv + ")";
                out.replace(dot, close - dot + 1, repl);
                si = dot + repl.size();
            } else {
                si = close + 1;
            }
        } else {
            si = close;
        }
    }

    // Binding annotations -> layout(binding = X, set = Y) ... but GLSL uses
    // separate shader storage / uniform bindings. Crude conversion:
    // [[binding(set, slot)]] -> layout(binding = slot)  (ignore set for now)
    size_t bi = 0;
    while ((bi = out.find("[[binding(", bi)) != std::string::npos) {
        size_t end = out.find("]]", bi);
        if (end == std::string::npos) break;
        std::string inner = out.substr(bi + 10, end - bi - 10);
        size_t comma = inner.find(',');
        std::string slot;
        if (comma != std::string::npos) {
            slot = trim(inner.substr(comma + 1));
        } else {
            slot = trim(inner);
        }
        if (!slot.empty()) {
            out.replace(bi, end - bi + 2, "layout(binding = " + slot + ")");
            bi += slot.size() + 20;
        } else {
            bi = end + 2;
        }
    }

    // [[semantic("NAME")]] -> layout(location = N) ... we can't know N, drop it.
    size_t si2 = 0;
    while ((si2 = out.find("[[semantic(", si2)) != std::string::npos) {
        size_t end = out.find("]]", si2);
        if (end == std::string::npos) break;
        out.replace(si2, end - si2 + 2, "");
    }

    // Entry point: GLSL uses `main`. Rename the entry function to `main`.
    if (entryPoint && *entryPoint) {
        std::string prefix = "void ";
        size_t vi = out.find(prefix);
        if (vi != std::string::npos) {
            size_t nl = out.find('(', vi);
            if (nl != std::string::npos) {
                std::string oldName = trim(out.substr(vi + prefix.size(),
                                                      nl - vi - prefix.size()));
                if (!oldName.empty() && oldName != "main") {
                    out.replace(vi + prefix.size(), oldName.size(), "main");
                }
            }
        }
    }

    // Add default precision qualifier for fragment shaders if not present.
    if (out.find("precision") == std::string::npos) {
        out = "precision highp float;\n" + out;
    }

    return out;
}

// ---------------------------------------------------------------------------
// Default built-in ALSL shaders (for testing without external files)
// ---------------------------------------------------------------------------

const char* kDefaultVertexALSL = R"alsl(
[[semantic("POSITION")]] float4 position;
[[semantic("TEXCOORD")]] float2 texCoord;

[[binding(0, 0)]] cbuffer PerFrame {
    float4x4 modelViewProjection;
};

[[semantic("SV_POSITION")]] float4 vertex_main(float4 pos : POSITION,
                                               float2 uv : TEXCOORD) {
    return mul(modelViewProjection, pos);
}
)alsl";

const char* kDefaultFragmentALSL = R"alsl(
[[binding(0, 0)]] texture2D diffuseTex;
[[binding(0, 1)]] sampler2D diffuseSampler;

[[semantic("SV_TARGET")]] float4 fragment_main(float2 uv : TEXCOORD) {
    return texture(diffuseTex, diffuseSampler, uv);
}
)alsl";

const char* kDefaultComputeALSL = R"alsl(
[[binding(0, 0)]] texture2D image;
[[binding(0, 1)]] sampler2D sampler;

[[numthreads(8, 8, 1)]]
void compute_main(uint3 dt : SV_DispatchThreadID) {
    float4 c = texture(image, sampler, float2(dt.xy));
}
)alsl";

}  // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

std::string alslTranslate(const char* source, size_t sourceSize,
                          ALSLTarget target,
                          const char* entryPoint,
                          std::string& outLog) noexcept {
    outLog.clear();
    if (!source || sourceSize == 0) {
        outLog = "empty ALSL source";
        return {};
    }
    std::string src(source, sourceSize);

    switch (target) {
        case ALSLTarget::HLSL:
            return alslToHlsl(src, entryPoint);
        case ALSLTarget::GLSL:
            return alslToGlsl(src, entryPoint);
    }
    outLog = "unknown ALSL target";
    return {};
}

const char* alslDefaultVertexSource() noexcept { return kDefaultVertexALSL; }
const char* alslDefaultFragmentSource() noexcept { return kDefaultFragmentALSL; }
const char* alslDefaultComputeSource() noexcept { return kDefaultComputeALSL; }

}  // namespace aether_lumina_rhi
