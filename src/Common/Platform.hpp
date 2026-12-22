#pragma once

#if defined(__linux__)
#define XR_PLATFORM_LINUX
#define XR_PLATFORM_POSIX
#define _XRAY_PLATFORM_MARKER "Linux"
#elif defined(__APPLE__)
#define XR_PLATFORM_APPLE
#define XR_PLATFORM_POSIX
#define _XRAY_PLATFORM_MARKER "Apple"
#else
#error Unsupported platform
#endif

#if defined(__amd64__) || defined(__x86_64__)
#define XR_ARCHITECTURE_X64
#define _XRAY_ARCHITECTURE_MARKER "64-bit"
#elif defined(__aarch64__)
#define XR_ARCHITECTURE_ARM64
#define _XRAY_ARCHITECTURE_MARKER "ARM 64-bit"
#else
#error Unsupported architecture
#endif

#if defined(__GNUC__)
#define XR_COMPILER_GCC __GNUC__
#else
#error Unsupported compiler
#endif
#include "Common/Compiler.inl"

#if defined(XR_PLATFORM_LINUX)
#include "Common/PlatformLinux.inl"
#elif defined(XR_PLATFORM_APPLE)
#include "Common/PlatformApple.inl"
#endif

#ifdef XRAY_STATIC_BUILD
#define _XRAY_STATIC_BUILD_MARKER "static"
#else
#define _XRAY_STATIC_BUILD_MARKER "shared"
#endif

#ifdef MASTER_GOLD
#define _XRAY_MASTER_GOLD_MARKER " Master Gold"
#else
#define _XRAY_MASTER_GOLD_MARKER
#endif

#if defined(NDEBUG)
#define _XRAY_CONFIGURATION_MARKER "Release"
#elif defined(MIXED)
#define _XRAY_CONFIGURATION_MARKER "Mixed"
#elif defined(DEBUG)
#define _XRAY_CONFIGURATION_MARKER "Debug"
#else
#error Unknown configuration
#endif

#define XRAY_BUILD_CONFIGURATION _XRAY_CONFIGURATION_MARKER _XRAY_MASTER_GOLD_MARKER
#define XRAY_BUILD_CONFIGURATION2 _XRAY_PLATFORM_MARKER " " _XRAY_ARCHITECTURE_MARKER ", " _XRAY_STATIC_BUILD_MARKER
