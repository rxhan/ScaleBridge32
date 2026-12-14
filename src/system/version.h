#pragma once
// Injected by scripts/pio_version.py
#ifndef SB32_VERSION
#define SB32_VERSION "0.0.0"
#endif
#ifndef SB32_BUILD
#define SB32_BUILD "nogit"
#endif
#ifndef SB32_ENV
#define SB32_ENV "unknown"
#endif

namespace sb32 {
constexpr const char* kProductName = "ScaleBridge32";
constexpr const char* kVersion = SB32_VERSION;
constexpr const char* kBuild = SB32_BUILD;
constexpr const char* kEnv = SB32_ENV;
}  // namespace sb32
