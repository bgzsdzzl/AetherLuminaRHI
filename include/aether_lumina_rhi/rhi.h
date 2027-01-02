// Copyright (c) 2026 bgzsdzzl
// Umbrella header for the AetherLuminaRHI library.
#pragma once

#include "Core.h"
#include "Resources.h"
#include "Pipeline.h"
#include "RayTracingPipeline.h"
#include "AccelerationStructure.h"
#include "Command.h"
#include "Memory.h"
#include "Device.h"
#include "HighLevel.h"
#include "SimpleApi.h"
#include "Reflection.h"
#include "ShaderCompiler.h"
#include "ALSL.h"

namespace aether_lumina_rhi {
RHI_API const char* versionString() noexcept;
RHI_API uint32_t versionMajor() noexcept;
RHI_API uint32_t versionMinor() noexcept;
RHI_API uint32_t versionPatch() noexcept;
}  // namespace aether_lumina_rhi


