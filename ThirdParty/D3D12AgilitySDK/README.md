# DirectX 12 Agility SDK

HIKARI ships the D3D12 runtime from the Agility SDK next to its executables, so
Shader Model 6.6 and newer runtime features do not depend on the Windows build
the player has. The host executables export `D3D12SDKVersion` and
`D3D12SDKPath` (`HIKARI/Gfx/Private/Gfx/HIKARI_D3D12AgilityExports.cpp`), and
`d3d12.dll` then loads `D3D12/D3D12Core.dll` from the executable's directory.

The binaries are not committed (the `bin/` folder is ignored like the other
local runtime payloads). Copy them from the `Microsoft.Direct3D.D3D12` NuGet
package, version 1.618.3, folder `build/native/bin/x64`:

```text
ThirdParty/D3D12AgilitySDK/
  bin/x64/D3D12Core.dll
  bin/x64/d3d12SDKLayers.dll
```

`Tools/Dependencies/Test-HikariDependencySnapshot.ps1` checks both files
against the hashes in `Tools/Dependencies/HIKARI_ThirdParty.lock.json`.

To move to another SDK release, replace both DLLs and the nuspec, update the
hashes in the lock file, and set `HIKARI_D3D12_AGILITY_SDK_VERSION` in
`cmake/HikariDependencies.cmake` to the release's `D3D12_SDK_VERSION`
(1.618.3 is 618).

`distributable files.txt` lists the files the license allows to be
redistributed with applications. Games receive only `D3D12Core.dll`;
`d3d12SDKLayers.dll` (the debug layer) is deployed with Debug and
EditorRelease builds.
