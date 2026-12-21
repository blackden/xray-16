Closes #<NN>

## Summary
- <bullet 1>
- <bullet 2>

## Architecture & Ratchet Delta
- `root_src_include_targets`: X -> Y
- `forbidden_layer_includes`: X -> Y
- `global_singleton_refs_l0_l3`: X -> Y
- `legacy_platform_macros`: X -> Y
- Module passport updated: `docs/modules/<module>.md` (or N/A)

## Verification
- [ ] `xr-dev build linux-headless-debug --jobs 2 --errors-only && xr-dev test`
- [ ] `xr-dev check` + `xr-dev graph --scope-check origin/main`
- [ ] Fresh-context `claude-worker reviewer` clean
- [ ] Dual GitHub Actions CI green (`ubuntu-latest` + `macos-latest`)
- [ ] `xr-dev air15` live check (if Level B/C): <saves tested + result>
