# Adds "Open with Clip Fitter" and "Compress with Clip Fitter" to the right-click menu of video
# files (.mp4, .mkv, .mov), for the current user only.
#
#   .\context-menu.ps1            add them (pointing at app\ClipFitter.exe next to this script)
#   .\context-menu.ps1 -Remove    take them away again
#
# Uses SystemFileAssociations, so they show up whichever program opens those files by default.

param(
    [switch]$Remove,
    [string[]]$Extensions = @(".mp4", ".mkv", ".mov")
)

$exe = Join-Path $PSScriptRoot "app\ClipFitter.exe"

# Explorer lists the entries in the order of their key names.
$entries = @(
    @{ Name = "ClipFitter"; Label = "Open with Clip Fitter"; Arguments = "" },
    @{ Name = "ClipFitterCompress"; Label = "Compress with Clip Fitter"; Arguments = "--compress " }
)

foreach ($extension in $Extensions) {
    foreach ($entry in $entries) {
        $key = "HKCU:\Software\Classes\SystemFileAssociations\$extension\shell\$($entry.Name)"
        if ($Remove) {
            Remove-Item $key -Recurse -ErrorAction SilentlyContinue
            Write-Output "removed '$($entry.Label)' from $extension"
            continue
        }
        if (-not (Test-Path $exe)) {
            throw "Build the app first: $exe was not found."
        }
        New-Item "$key\command" -Force | Out-Null
        Set-Item $key -Value $entry.Label
        New-ItemProperty $key -Name Icon -Value "`"$exe`",0" -Force | Out-Null
        Set-Item "$key\command" -Value "`"$exe`" $($entry.Arguments)`"%1`""
        Write-Output "added '$($entry.Label)' to $extension -> $exe"
    }
}
