<#
.SYNOPSIS
  Short films of Rysum for Reels, TikTok, Shorts and YouTube: a MIDI file played by the plugin, the 3D Saal
  (or a page of the plugin) filmed with a fixed camera move, rendered offline frame by frame, so every take
  looks and sounds the same. Sound and picture are made together (48000 / fps samples per frame) and put
  into one .mp4 (H.264 + AAC) per format.

.EXAMPLE
  # the example (an own little chorale, nothing downloaded): three formats, the camera circling the organ
  py scripts/video/make_example_midi.py $env:TEMP\rysum_beispiel.mid
  scripts/make-video.ps1 -Midi $env:TEMP\rysum_beispiel.mid -Besetzung scripts/video/beispiel.besetzung.json

.EXAMPLE
  # a piece of one's own, 30 s from bar 1, walking up the nave of the Kathedrale, only the vertical format
  scripts/make-video.ps1 -Midi D:\Noten\bwv578.mid -Besetzung D:\Noten\bwv578.json -Room Kathedrale `
                         -Camera nave -Formats vertical -Seconds 30

.EXAMPLE
  # which tracks a MIDI file has (to write its Besetzung)
  scripts/make-video.ps1 -Midi D:\Noten\bwv578.mid -List

.EXAMPLE
  # a take played in the plugin (F9 in the 3D view): replayed at 60 fps, from behind the player, with subtitles
  scripts/make-video.ps1 -Take "D:\RYSUM_plugin\video-renders\takes\take_2026-12-08_20-15-00.rysumtake" `
                         -Camera follow -Subtitles D:\Filme\wurf.srt
#>
param(
    [Parameter(Mandatory = $false)] [string] $Midi,
    [string] $Take,
    [string] $Besetzung,
    [string] $Patch,
    [string] $Room,
    [ValidateSet('orbit', 'front', 'nave', 'dolly', 'rise', 'still', 'performed', 'follow')] [string] $Camera = 'orbit',
    [string] $View = 'saal',
    [string[]] $Formats = @('vertical', 'square', 'landscape'),
    [double] $Seconds = 0,
    [double] $Start = 0,
    [double] $Tail = 4,
    [double] $Tempo = 0,
    [int] $Fps = 30,
    [ValidateSet('binaural', 'stereo')] [string] $Output = 'binaural',
    [ValidateSet('camera', 'fixed')] [string] $Ears = 'camera',
    [string] $Caption,
    [string] $Subtitles,
    [string] $Style,
    [double] $Grain = -1,
    [string] $Fade,
    [string] $Name,
    [string] $Out,                       # (default: <video root>ideo-renders - never in the repository)
    [string] $VideoRoot,                 # (default: as the plugin has it - see scriptsideoideo-root.ps1)
    [string] $Samples,
    [string] $Exe,
    [int] $Crf = 18,
    [string] $SavePatch,
    [switch] $List,
    [switch] $KeepParts
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'videoideo-root.ps1')
$VideoRoot = Get-RysumVideoRoot $VideoRoot
$renders = Use-RysumVideoRoot $VideoRoot
if (-not $Out) { $Out = $renders }
if (-not $Samples) { $Samples = Join-Path $repo 'rysum-samples' }
if (-not $Exe) { $Exe = Join-Path $repo 'plugin\build-dev2\RysumVideo_artefacts\Release\RysumVideo.exe' }
if (-not (Test-Path $Exe)) {
    throw "RysumVideo.exe not found at $Exe - build it: cmake --build plugin/build-dev2 --config Release --target RysumVideo"
}
$ffmpeg = Get-Command ffmpeg -ErrorAction SilentlyContinue
$ffprobe = Get-Command ffprobe -ErrorAction SilentlyContinue
if (-not $List -and (-not $ffmpeg -or -not $ffprobe)) {
    throw "ffmpeg / ffprobe are not on the PATH. Install them (for example: winget install Gyan.FFmpeg) and open a new terminal."
}

# (a take: 60 frames a second and what the player saw, unless asked otherwise)
if ($Take -and -not $PSBoundParameters.ContainsKey('Fps')) { $Fps = 60 }
if ($Take -and -not $PSBoundParameters.ContainsKey('Camera')) { $Camera = 'performed' }
if ($Take -and -not $PSBoundParameters.ContainsKey('Tail')) { $Tail = 2 }
$a = @('--samples', $Samples)
if ($Midi) { $a += @('--midi', (Resolve-Path $Midi).Path) }
if ($Take) { $a += @('--take', (Resolve-Path $Take).Path) }
if ($List) {
    if (-not $Midi) { throw '-List needs -Midi' }
    & $Exe @a --out $env:TEMP --list
    exit $LASTEXITCODE
}
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
if (-not $Name) { $Name = if ($Take) { [IO.Path]::GetFileNameWithoutExtension($Take) } elseif ($Midi) { [IO.Path]::GetFileNameWithoutExtension($Midi) } else { 'rysum' } }
$Name = "${Name}_$Camera"
$a += @('--out', $Out, '--name', $Name, '--camera', $Camera, '--view', $View, '--formats', ($Formats -join ','),
        '--fps', $Fps, '--output', $Output, '--ears', $Ears, '--tail', $Tail, '--ffmpeg', $ffmpeg.Source, '--crf', $Crf)
if ($Besetzung) { $a += @('--besetzung', (Resolve-Path $Besetzung).Path) }
if ($Patch) { $a += @('--patch', $Patch) }
if ($Room) { $a += @('--room', $Room) }
if ($Seconds -gt 0) { $a += @('--seconds', $Seconds) }
if ($Start -gt 0) { $a += @('--start', $Start) }
if ($Tempo -gt 0) { $a += @('--tempo', $Tempo) }
if ($Caption) { $a += @('--caption', $Caption) }
if ($Subtitles) { $a += @('--subtitles', (Resolve-Path $Subtitles).Path) }
if ($Style) { $a += @('--style', (Resolve-Path $Style).Path) }
if ($Grain -ge 0) { $a += @('--grain', $Grain) }
if ($Fade) { $a += @('--fade', $Fade) }
if ($SavePatch) { $a += @('--save-patch', $SavePatch) }

Write-Host "rendering (offline, frame by frame) ..."
& $Exe @a
if ($LASTEXITCODE -ne 0) { throw "RysumVideo failed ($LASTEXITCODE)" }

# sound and picture into one file each; then what came out, as ffprobe sees it
$wav = Join-Path $Out "$Name.wav"
foreach ($f in $Formats) {
    $video = Join-Path $Out "${Name}_$f.video.mp4"
    $final = Join-Path $Out "${Name}_$f.mp4"
    & $ffmpeg.Source -hide_banner -loglevel error -y -i $video -i $wav -map 0:v:0 -map 1:a:0 -c:v copy `
        -c:a aac -b:a 256k -ar 48000 -shortest -movflags +faststart $final
    if ($LASTEXITCODE -ne 0) { throw "ffmpeg could not put $video and $wav together" }
    if (-not $KeepParts) { Remove-Item $video }
    $info = & $ffprobe.Source -v error -show_entries 'format=duration:stream=codec_type,codec_name,width,height,r_frame_rate,sample_rate,channels,duration' -of json $final | ConvertFrom-Json
    $v = $info.streams | Where-Object codec_type -eq 'video'
    $s = $info.streams | Where-Object codec_type -eq 'audio'
    '{0}: {1}x{2} {3} {4} fps, {5} {6} Hz {7} ch, {8:N2} s (picture {9:N2} s, sound {10:N2} s)' -f `
        (Split-Path -Leaf $final), $v.width, $v.height, $v.codec_name, $v.r_frame_rate, $s.codec_name, $s.sample_rate, `
        $s.channels, [double]$info.format.duration, [double]$v.duration, [double]$s.duration | Write-Host
}
if (-not $KeepParts) { Remove-Item $wav }
Write-Host "done: $Out"
