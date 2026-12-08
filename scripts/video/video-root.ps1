# The folder for everything of the films, as the plugin has it (RysumProcessor::getVideoRoot): dot-source this file.
#   -VideoRoot (given to a script) > $env:RYSUM_VIDEO_ROOT > the line in %APPDATA%\Rysum\video-root.txt (the 3D
#   view's "Videoordner" writes it) > Documents\Rysum.
# Inside it: video-renders (renders), video-renders\takes (takes, F9), video-renders\bin (the RysumVideo copy),
# video-renders\tmp (working files: TEMP and TMP point there, so ffmpeg, Python and RysumVideo write nothing to C:\).

function Get-RysumVideoRoot([string] $Given) {
    if ($Given) { return $Given }
    if ($env:RYSUM_VIDEO_ROOT) { return $env:RYSUM_VIDEO_ROOT }
    $f = Join-Path $env:APPDATA 'Rysum\video-root.txt'
    if (Test-Path $f) {
        $line = ((Get-Content -Raw -Encoding UTF8 $f) -split "`n")[0].Trim()
        if ($line) { return $line }
    }
    return Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Rysum'
}

# the renders' folder of a root, and TEMP / TMP moved into it for this process and what it starts
function Use-RysumVideoRoot([string] $Root) {
    $renders = Join-Path $Root 'video-renders'
    $tmp = Join-Path $renders 'tmp'
    New-Item -ItemType Directory -Force $tmp | Out-Null
    $env:TEMP = $tmp
    $env:TMP = $tmp
    return $renders
}
