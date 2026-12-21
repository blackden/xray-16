# Changelog

All notable changes to the Modular X-Ray Engine (`blackden/xray-16`) are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### M0 — Repository Setup, Baseline & Quality Harness
- Forked `OpenXRay/xray-16:dev` (`2a8e51405`) into `blackden/xray-16` (`main` default branch) while preserving full OpenXRay/GSC git history.
- Added `CMakePresets.json` (`linux-headless-debug`, `linux-asan-ubsan`, `linux-release`, `macos-arm64-debug`, `macos-arm64-release`, `macos-arm64-tracy`) and macOS `Brewfile`.
- Added `tools-rs/crates/xr-dev` CLI for bounded builds, testing, architecture ratchet verification, dependency graphing, and `air15` macOS testing.
- Established Day-1 engineering harness: `.clang-format`, `.git-blame-ignore-revs`, `AGENTS.md`, `.agents/skills/xray-dev/SKILL.md`, ADRs `0001`–`0004`, module passport scaffold (`docs/modules/`), GitHub Issue/PR templates, and dual CI (`ubuntu-latest` + `macos-latest`).
