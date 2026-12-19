# AGENTS.md

## Rule

Only comments that contain a full URL link (`http://<host>...` or `https://<host>...`) are allowed
in this codebase.

Do not add comments without a URL link. Legal/license/attribution notices (including `ported from`
and `THIRD_PARTY.md` notes), shebangs (`#!`), inline `/*param*/` parameter-name comments, and tool
directives (`NOLINT*`, `clang-format`, `noqa`, and machine-parsed shader metadata such as
`// profile:` / `// passes:`) are exempt. Golden test fixtures, importer fixtures, and
`fsr_easu.hlsl` / `fsr_rcas.hlsl` are excluded from stripping.

Verify with:

```bash
python3 .github/scripts/check-comments.py --check
```
