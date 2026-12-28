# Updater cleanup regression test

The test runs the production cleanup and SFO parser on the host using a built
PS4Hub v1.29 PKG as a fixture. It creates a new, disposable directory and rejects
an existing directory. It verifies that a running 1.28 preserves a pending 1.29,
that matching older/current versions are removed, and that malformed packages, other title IDs,
version mismatches, partial downloads, nested files and unrelated files are retained.
Version comparison is numeric, including equivalent 2.0 and 2.00.

From `ps4hub/`, with a Windows C++17 compiler and MSVC/Windows SDK installed:

```powershell
clang++ -std=c++17 -D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH -Isrc src/update_cleanup.cpp src/sfo_parser.cpp tests/update_cleanup_test.cpp -o build/update_cleanup_test.exe
./build/update_cleanup_test.exe ./ps4hub.pkg ./build/cleanup-test-fixtures
```

Use a new fixture-directory name for each run. The compiler compatibility define
allows the bundled Clang 18 to use the installed newer MSVC STL for this host test.
It is not used for PS4 builds.

Console flow: run the test build (APP_VER and APP_VERSION 1.28), download 1.29,
verify that installation instructions include GoldHEN Package Source/all drives,
restart 1.28 and confirm the 1.29 PKG is retained, install 1.29 manually, then
launch it and confirm `/data/pkg/PS4Hub-v1.29.pkg` and older matching PS4Hub updater packages have been removed. Automatic
installation APIs must not be invoked by the updater.

# Host tests for NTFS, transfers and BGFT recovery

These run the production headers/sources on Windows with small shims from
`tests/host_shims/`; no PKG or console is needed:

```powershell
$f = "-std=c++17", "-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH"
clang++ $f tests/partition_scan_test.cpp src/partition_scan.cpp -o build/part.exe
clang++ $f -Itests/host_shims tests/transfer_test.cpp -o build/transfer.exe
clang++ $f -Itests/host_shims tests/bgft_register_test.cpp -o build/bgft.exe
clang++ $f tests/github_releases_test.cpp src/github_releases.cpp -o build/github.exe
```

- `partition_scan_test`: GPT (incl. >2 TB, 4K sectors, backup header), MBR with
  logical partitions, disks without a table, damaged and foreign contents.
- `transfer_test`: HTTP range parsing and the threaded USB copy.
- `bgft_register_test`: leftover download recovery (`0x80990015`).
- `github_releases_test`: release cache and the fallback when the GitHub API
  limit is used up.
