---
name: lunaone-upstream-appimage
description: Rebase LunaONE onto upstream 2.1 or newer while preserving GitHub Actions and Linux AppImage support, validate the Linux build, and publish a fork release.
---

# LunaONE upstream rebase and AppImage release

Use this skill when updating the `TechDevangelist/LunaONE` fork from `kazar-root/LunaONE` and publishing AppImages for `V{major}.{minor}[.{patch}]`.

## 1. Prepare

1. Confirm the worktree is clean:

   ```sh
   git status --short --branch
   ```

2. Ensure these remotes exist:

   ```sh
   git remote get-url origin
   git remote add upstream https://github.com/kazar-root/LunaONE.git 2>/dev/null || \
     git remote set-url upstream https://github.com/kazar-root/LunaONE.git
   git fetch --tags upstream
   ```

3. Confirm the upstream version in `upstream/main`:

   ```sh
   git show upstream/main:CMakeLists.txt | sed -n '1,5p'
   ```

## 2. Rebase fork commits

Preserve these fork areas while replaying commits onto the latest upstream main:

- `.github/workflows/build.yml`
- `.github/workflows/release.yml`
- `scripts/package-appimage.sh`
- `app/android/build-apk.sh`
- `app/src/core/atomic_file_replace.hpp`
- `app/src/core/self_update.cpp`
- `app/src/core/update_check.cpp`
- `cmake/StreamingDependencies.cmake`
- `tests/recent_games_test.cpp`

Run:

```sh
git rebase upstream/main
```

If a conflict appears:

- `README.md`: keep upstream 2.1 or newer content and replace the Linux download row with:
  `Linux (AMD64 or ARM64) | LunaONE-V{version}-Linux-amd64.AppImage or LunaONE-V{version}-Linux-arm64.AppImage`
- `app/android/build-apk.sh`: keep upstream edition support and read `app_version` dynamically from `CMakeLists.txt`.
- Prefer upstream for unrelated source changes.
- Preserve fork fixes for Windows persistence, Windows libSRTP format warnings, and Android SDK/NDK paths.
- Remove conflict markers, stage files, and continue:

  ```sh
  git add <resolved-files>
  GIT_EDITOR=true git rebase --continue
  ```

Do not skip upstream source changes.

## 3. Validate

Verify the rebased version:

```sh
sed -n '1,5p' CMakeLists.txt
ruby -e 'require "yaml"; ARGV.each { |p| YAML.load_file(p, aliases: true); puts "#{p}: ok" }' \
  .github/workflows/build.yml .github/workflows/release.yml
bash -n scripts/package-appimage.sh app/android/build-apk.sh
```

Build and test Linux:

```sh
cmake --preset linux
cmake --build --preset linux
ctest --preset linux
scripts/package-appimage.sh amd64
```

Confirm the AppImage is an amd64 ELF artifact:

```sh
file dist/*.AppImage
ls -lh dist/*.AppImage
```

Remove local generated AppImages after verification unless they are needed for debugging.

## 4. Publish the rebased branch

Push the rewritten local branch explicitly:

```sh
git push --force-with-lease origin main
```

Do not force-push if the lease shows unexpected remote commits.

## 5. Tag and trigger release

Read the project version:

```sh
version="$(sed -n 's/^project(LunaONE VERSION \([^ ]*\).*/\1/p' CMakeLists.txt)"
echo "$version"
git tag -a "V${version}" -m "LunaONE V${version}"
git push origin "V${version}"
```

The `release.yml` workflow will build Linux amd64 and arm64 AppImages plus the configured platform matrix, then publish artifacts to the GitHub release.

Do not create a second tag if `V${version}` already exists; verify the existing release and rerun dispatch if only a rebuild is needed.

## 6. Verify

```sh
gh run list --workflow release.yml --limit 5
gh release view "V${version}" --repo TechDevangelist/LunaONE
```

Confirm the release contains:

- `LunaONE-V${version}-Linux-amd64.AppImage`
- `LunaONE-V${version}-Linux-arm64.AppImage`
- `SHA256SUMS.txt`
