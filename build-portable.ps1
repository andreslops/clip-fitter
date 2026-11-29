# Builds the self-contained exe to share: .NET and ffmpeg are packed inside, so the other PC
# only needs 64-bit Windows 10 or 11.
#
#   .\build-portable.ps1                              writes dist\ClipFitter.exe and dist\ClipFitter.zip
#   .\build-portable.ps1 -FfmpegFolder D:\ffmpeg      takes ffmpeg from another folder
#
# Needs the .NET 8 SDK and an ffmpeg build with libx264 (bin\ffmpeg.exe, bin\ffprobe.exe, LICENSE).
# ffmpeg builds with libx264 are GPL software: the zip includes its licence; also say where the
# source is when sharing.

param([string]$FfmpegFolder = "C:\ffmpeg")

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"    # the progress bar makes zipping much slower

if (-not (Get-Command dotnet -ErrorAction SilentlyContinue)) {
    throw "The .NET 8 SDK was not found: https://dotnet.microsoft.com/download/dotnet/8.0"
}
foreach ($file in "bin\ffmpeg.exe", "bin\ffprobe.exe", "LICENSE") {
    if (-not (Test-Path (Join-Path $FfmpegFolder $file))) {
        throw "$file was not found in $FfmpegFolder. Point -FfmpegFolder at an ffmpeg build."
    }
}
$FfmpegFolder = (Resolve-Path $FfmpegFolder).Path.TrimEnd('\')

$project = Join-Path $PSScriptRoot "ClipFitter"
$dist = Join-Path $PSScriptRoot "dist"
$exe = Join-Path $dist "ClipFitter.exe"
$licence = Join-Path $dist "ffmpeg-LICENSE.txt"
$zip = Join-Path $dist "ClipFitter.zip"

Write-Output "Building $exe ..."
dotnet publish $project -c Release -p:Portable=true "-p:FfmpegFolder=$FfmpegFolder" -o $dist
if ($LASTEXITCODE -ne 0) {
    throw "The build failed."
}

Write-Output "Zipping ..."
Copy-Item (Join-Path $FfmpegFolder "LICENSE") $licence -Force
Compress-Archive -Path $exe, $licence -DestinationPath $zip -Force

foreach ($file in $exe, $zip) {
    Write-Output ("{0}  ({1:N0} MB)" -f $file, ((Get-Item $file).Length / 1e6))
}
