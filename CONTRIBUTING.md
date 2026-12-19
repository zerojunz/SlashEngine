# Contributing to SlashEngine

[AGENTS.md](AGENTS.md) holds the project's single standing rule: only comments containing a full
URL link (`http://<host>...` or `https://<host>...`) are allowed (excluding legal/license notices,
shebangs, `/*param*/` parameter-name comments, and tool directives).

## Build and test

```bash
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

CI checks:

```bash
cmake --preset ci && cmake --build --preset ci && ctest --preset ci
python3 .github/scripts/check-comments.py --check
find engine tools tests examples -name '*.cpp' -o -name '*.hpp' | xargs clang-format-18 --dry-run --Werror
.github/scripts/check-libcxx.py
```

## License

SlashEngine is licensed under Apache 2.0. Contributions are licensed under the same terms as
described in [LICENSE](LICENSE).
