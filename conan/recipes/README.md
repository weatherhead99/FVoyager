# Patched ConanCenter recipes

Copies of ConanCenter recipes that no longer build as published, exported
into the local Conan cache before `conan install`, where they are used
instead of ConanCenter's:

```bash
conan export conan/recipes/mpdecimal --version 2.5.0
```

| Recipe | Why | Drop it when |
|---|---|---|
| `mpdecimal/2.5.0` | bytereef.org no longer serves the 2.5.0 release, and ConanCenter's `cpython` pins exactly 2.5.0 on macOS (newer versions leave `_decimal` unimportable there, its recipe says). Our `conandata.yml` adds the Internet Archive's copy as a mirror; the SHA-256 is unchanged. Only macOS needs it. | ConanCenter's recipe has a working URL, or `cpython` moves on |

Each copy says in its `conandata.yml` which conan-center-index commit it
came from. ConanCenter's recipes are MIT-licensed.
