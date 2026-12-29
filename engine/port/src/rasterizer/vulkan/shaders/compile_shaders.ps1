$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$glslang = $null

$candidates = @(
    (Join-Path $scriptDir "..\..\..\..\build\tools\glslang\bin\glslang.exe"),
    (Join-Path $scriptDir "..\..\..\..\build\tools\glslang\bin\glslangValidator.exe")
)
$cmd = Get-Command glslangValidator -ErrorAction SilentlyContinue
if ($cmd) { $candidates += $cmd.Source }
$sdkHits = Get-ChildItem "C:\VulkanSDK" -Recurse -Filter "glslangValidator.exe" -ErrorAction SilentlyContinue | Sort-Object FullName -Descending
if ($sdkHits) { $candidates += ($sdkHits | Select-Object -ExpandProperty FullName) }

foreach ($c in $candidates) {
    if ($c -and (Test-Path $c)) { $glslang = $c; break }
}
if (-not $glslang) {
    throw "glslangValidator executable not found"
}
Write-Host "Using glslang: $glslang"

& $glslang -V --vn k_ui_2d_vert_spv (Join-Path $scriptDir "ui_2d.vert") -o (Join-Path $scriptDir "ui_2d_vert.spv.h")
if ($LASTEXITCODE -ne 0) { throw "ui_2d.vert compile failed" }

& $glslang -V --vn k_ui_2d_frag_spv (Join-Path $scriptDir "ui_2d.frag") -o (Join-Path $scriptDir "ui_2d_frag.spv.h")
if ($LASTEXITCODE -ne 0) { throw "ui_2d.frag compile failed" }

& $glslang -V --vn k_world_3d_vert_spv (Join-Path $scriptDir "world_3d.vert") -o (Join-Path $scriptDir "world_3d_vert.spv.h")
if ($LASTEXITCODE -ne 0) { throw "world_3d.vert compile failed" }

& $glslang -V --vn k_world_3d_frag_spv (Join-Path $scriptDir "world_3d.frag") -o (Join-Path $scriptDir "world_3d_frag.spv.h")
if ($LASTEXITCODE -ne 0) { throw "world_3d.frag compile failed" }

& $glslang -V --vn k_postprocess_vert_spv (Join-Path $scriptDir "postprocess.vert") -o (Join-Path $scriptDir "postprocess_vert.spv.h")
if ($LASTEXITCODE -ne 0) { throw "postprocess.vert compile failed" }

& $glslang -V --vn k_postprocess_frag_spv (Join-Path $scriptDir "postprocess.frag") -o (Join-Path $scriptDir "postprocess_frag.spv.h")
if ($LASTEXITCODE -ne 0) { throw "postprocess.frag compile failed" }

& $glslang -V --vn k_shadow_depth_vert_spv (Join-Path $scriptDir "shadow_depth.vert") -o (Join-Path $scriptDir "shadow_depth_vert.spv.h")
if ($LASTEXITCODE -ne 0) { throw "shadow_depth.vert compile failed" }

& $glslang -V --vn k_loading_compose_frag_spv (Join-Path $scriptDir "loading_compose.frag") -o (Join-Path $scriptDir "loading_compose_frag.spv.h")
if ($LASTEXITCODE -ne 0) { throw "loading_compose.frag compile failed" }

Write-Host "Compiled UI 2D, World 3D, Post-Process, Shadow Depth, and Loading Compose Vulkan shaders successfully."
