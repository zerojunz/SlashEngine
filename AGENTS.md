# AGENTS.md

## Rule

Only comments that contain a URL link (`http://` or `https://`) are allowed in this codebase.

Do not add comments without a URL link. Legal/license notices, shebangs (`#!`), and tool
directives (`NOLINT`, `clang-format`, `noqa`, and machine-parsed shader metadata such as
`// profile:` / `// passes:`) are exempt.

Verify with:

```bash
python3 .github/scripts/check-comments.py --check
```
