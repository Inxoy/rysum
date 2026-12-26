<#
.SYNOPSIS
  Finished social-media films from an edit plan (scripts/video/plans/<id>.json), in the Rysum look.

  1. Timeline: renders the plan's clips with RysumVideo (cached, so only changed clips are rendered again;
     a clip is a camera preset or a performed take), puts in the title cards, cuts or dissolves the shots,
     lays the voiceover takes into their slots, ducks the organ under the voice and sets the loudness.
  2. Effects: digital artifacts on short windows of the film (datamosh, pixel sort, macroblocks, stutter),
     deterministic, optionally on every note attack.
  3. Finish: RGB split, tear and scanlines, grain, the captions and subtitles in the Rysum style
     (scripts/video/rysum-style.json: Rysum Fell, Fraktur, the col:: palette, a rubric initial), fades,
     one .mp4 per format.

  Without voiceover takes it makes a draft (the voice lines as subtitles), named ..._draft.mp4.

.EXAMPLE
  scripts/video/assemble-video.ps1 -Plan 01 -Lang de -Sheet         # what to record (voice and takes)
.EXAMPLE
  scripts/video/assemble-video.ps1 -Plan 01 -Lang de                # the film
.EXAMPLE
  scripts/video/assemble-video.ps1 -All -Lang de                    # every film
.EXAMPLE
  scripts/video/assemble-video.ps1 -Plan 06 -Placeholder            # test pictures instead of the renderer
#>
param(
    [string] $Plan,
    [switch] $All,
    [ValidateSet('de', 'en')] [string] $Lang = 'en',
    [string[]] $Formats,
    [string] $Out,
    [string] $Voice,
    [string] $MidiDir,
    [string] $Takes,
    [string] $Samples,
    [string] $Exe,
    [switch] $Placeholder,
    [switch] $NoSubtitles,
    [switch] $NoEffects,
    [switch] $Draft,
    [switch] $Sheet,
    [switch] $Force,
    [string] $VideoRoot
)
$ErrorActionPreference = 'Stop'
[Threading.Thread]::CurrentThread.CurrentCulture = [Globalization.CultureInfo]::InvariantCulture
$inv = [Globalization.CultureInfo]::InvariantCulture
$utf8 = New-Object Text.UTF8Encoding($false)

# ---------------------------------------------------------------------------------------------------------
# where things are: this checkout, and the main checkout (a worktree has no build and no samples of its own)
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$main = $repo
try {
    $common = (& git -C $repo rev-parse --path-format=absolute --git-common-dir 2>$null)
    if ($LASTEXITCODE -eq 0 -and $common) { $main = Split-Path -Parent ($common -replace '/', '\') }
} catch { }
function First-Existing([string[]] $paths) { foreach ($p in $paths) { if ($p -and (Test-Path $p)) { return $p } }; return $paths[0] }
if (-not $Exe) {
    $rel = 'plugin\build-dev2\RysumVideo_artefacts\Release\RysumVideo.exe'
    $Exe = First-Existing @((Join-Path $repo $rel), (Join-Path $main $rel))
}
if (-not $Samples) { $Samples = First-Existing @((Join-Path $repo 'rysum-samples'), (Join-Path $main 'rysum-samples')) }
. (Join-Path $PSScriptRoot 'video-root.ps1')
$VideoRoot = Get-RysumVideoRoot $VideoRoot
$rendersRoot = Use-RysumVideoRoot $VideoRoot      # <video root>\video-renders, never in the repository; TEMP in it
if (-not $Out) { $Out = Join-Path $rendersRoot 'social' }
if (-not $Voice) { $Voice = Join-Path $Out 'voiceover' }
if (-not $MidiDir) { $MidiDir = Join-Path $rendersRoot 'midi' }
if (-not $Takes) { $Takes = Join-Path $rendersRoot 'takes' }
$planDir = Join-Path $PSScriptRoot 'plans'
$glitchPy = Join-Path $PSScriptRoot 'glitch.py'
$style = (Get-Content -Raw -Encoding UTF8 (Join-Path $PSScriptRoot 'rysum-style.json')) | ConvertFrom-Json

$ffmpeg = (Get-Command ffmpeg -ErrorAction SilentlyContinue)
$ffprobe = (Get-Command ffprobe -ErrorAction SilentlyContinue)
if (-not $Sheet -and (-not $ffmpeg -or -not $ffprobe)) {
    throw 'ffmpeg / ffprobe are not on the PATH (winget install Gyan.FFmpeg, then open a new terminal).'
}
$py = Get-Command py -ErrorAction SilentlyContinue
if (-not $py) { $py = Get-Command python -ErrorAction SilentlyContinue }

# ---------------------------------------------------------------------------------------------------------
# small helpers
function P($o, [string] $name, $default = $null) {
    if ($null -eq $o) { return $default }
    $p = $o.PSObject.Properties[$name]
    if ($p -and $null -ne $p.Value) { return $p.Value }
    return $default
}
function N([double] $x) { return $x.ToString('0.####', $inv) }
function Hash([string] $s) {
    $sha = [Security.Cryptography.SHA1]::Create()
    return (($sha.ComputeHash($utf8.GetBytes($s)) | ForEach-Object { $_.ToString('x2') }) -join '').Substring(0, 16)
}
function Seed-Of([string] $s) { return [Convert]::ToInt32((Hash $s).Substring(0, 6), 16) }
function Text-Of($o) {
    # a text in the plan: a plain string, or { "de": ..., "en": ... }
    if ($null -eq $o) { return '' }
    if ($o -is [string]) { return $o }
    $t = P $o $Lang
    if ($null -eq $t) { $t = P $o 'de' '' }
    return [string]$t
}
function Duration([string] $file) {
    $d = & $ffprobe.Source -v error -show_entries format=duration -of csv=p=0 $file
    return [double]::Parse(($d | Select-Object -First 1), $inv)
}
function Run-Ffmpeg([string[]] $a, [string] $what) {
    & $ffmpeg.Source -hide_banner -loglevel error -y @a
    if ($LASTEXITCODE -ne 0) { throw "ffmpeg failed: $what" }
}
function Run-Py([string[]] $a, [string] $what) {
    if (-not $py) { throw "Python (py) is needed for: $what" }
    & $py.Source @a | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "failed: $what" }
}
function Write-Utf8([string] $path, [string] $text) { [IO.File]::WriteAllText($path, $text, $utf8) }
$formatSize = @{ vertical = @(1080, 1920); square = @(1080, 1080); landscape = @(1920, 1080) }
if ($Formats) {
    # (-Formats vertical,square from cmd or -File arrives as one string)
    $Formats = @($Formats | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    foreach ($f in $Formats) { if (-not $formatSize.ContainsKey($f)) { throw "unknown format '$f' (vertical, square, landscape)" } }
}
function Hex-Of([string] $name) {
    $c = P $style.colors $name $null
    if ($c) { return $c } else { return $name }
}
# ASS colour from "#rrggbb" (alpha 0 = opaque, 255 = clear)
function Ass-Color([string] $hex, [int] $alpha = 0) {
    $h = $hex.TrimStart('#')
    return ('&H{0:X2}{1}{2}{3}' -f $alpha, $h.Substring(4, 2), $h.Substring(2, 2), $h.Substring(0, 2)).ToUpper()
}
function Ass-Time([double] $t) {
    if ($t -lt 0) { $t = 0 }
    $cs = [int][Math]::Round($t * 100)
    return '{0}:{1:00}:{2:00}.{3:00}' -f [int][Math]::Floor($cs / 360000), [int][Math]::Floor(($cs % 360000) / 6000), [int][Math]::Floor(($cs % 6000) / 100), ($cs % 100)
}
function Ass-Text([string] $s) { return $s.Replace('\', '/').Replace('{', '(').Replace('}', ')').Replace("`r", '').Replace("`n", '\N') }

# ---------------------------------------------------------------------------------------------------------
# the plans to make
$plans = @()
if ($All) { $plans = Get-ChildItem $planDir -Filter '*.json' | Where-Object { $_.Name -notlike 'film-*' } | Sort-Object Name | ForEach-Object { $_.FullName } }
elseif ($Plan) {
    if (Test-Path $Plan) { $plans = @((Resolve-Path $Plan).Path) }
    else {
        $hit = Get-ChildItem $planDir -Filter '*.json' | Where-Object { $_.BaseName -like "$Plan*" } | Select-Object -First 1
        if (-not $hit) { throw "no plan '$Plan' in $planDir" }
        $plans = @($hit.FullName)
    }
} else { throw 'give -Plan <id or file> or -All' }

# ---------------------------------------------------------------------------------------------------------
# RysumVideo runs from a copy (video-renders\bin): the build's own exe stays free to be relinked
$script:runExe = $null
function Get-RunExe {
    if ($script:runExe) { return $script:runExe }
    $bin = Join-Path $rendersRoot 'bin'
    New-Item -ItemType Directory -Force $bin | Out-Null
    $copy = Join-Path $bin 'RysumVideo.exe'
    if (-not (Test-Path $copy) -or (Get-Item $Exe).LastWriteTimeUtc -ne (Get-Item $copy).LastWriteTimeUtc) {
        Copy-Item $Exe $copy -Force
        Write-Host "  (RysumVideo copied to $bin)"
    }
    $script:runExe = $copy
    return $copy
}

# a performed take (F9 in the standalone's 3D view): <name>.rysumtake in -Takes, or where the plugin saves
# them (Documents\Rysum\Takes)
function Find-Take([string] $name) {
    foreach ($d in @($Takes, (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Rysum\Takes'))) {   # (and where older versions of the plugin saved them)
        if (-not (Test-Path $d)) { continue }
        $f = Get-ChildItem $d -File -Filter '*.rysumtake' | Where-Object { $_.BaseName -eq $name } | Select-Object -First 1
        if ($f) { return $f }
    }
    return $null
}

# a take's header (RysumVideo --take f --info): length, notes, acts with their times
function Take-Info($take) {
    $j = (& (Get-RunExe) --take $take.FullName --info 2>$null) | Out-String
    if ($LASTEXITCODE -ne 0 -or $j.IndexOf('{') -lt 0) { throw "RysumVideo could not read the take $($take.FullName)" }
    return ($j.Substring($j.IndexOf('{'), $j.LastIndexOf('}') - $j.IndexOf('{') + 1) | ConvertFrom-Json)
}

# ---------------------------------------------------------------------------------------------------------
# one clip, rendered (or taken from the cache): returns video files per format, the wav, its note-on times
function Get-Clip($clip, [string[]] $fmts, $pl) {
    $fps = [int](P $pl 'fps' 30)
    $seconds = [double](P $clip 'seconds' 10)
    $midi = P $clip 'midi'
    $bes = P $clip 'besetzung'
    $takeName = [string](P $clip 'take' '')
    # generated MIDI starts after a second of silence: the film's light settles in it (the shots' in/out
    # points stay counted from the first note; a MIDI file and a take are taken as they are)
    $pre = if ($midi -and -not ($midi -is [string])) { [double](P $clip 'preroll' 1.0) } else { 0.0 }
    $len = $seconds + $pre
    $tempo = [double](P $clip 'tempo' 0)
    $tf = if ($tempo -gt 0) { $tempo } else { 1.0 }
    $desc = [ordered]@{
        midi = if ($midi -is [string]) { $midi } elseif ($midi) { ($midi | ConvertTo-Json -Depth 20 -Compress) } else { '' }
        bes = if ($bes -is [string]) { $bes } elseif ($bes) { ($bes | ConvertTo-Json -Depth 20 -Compress) } else { '' }
        patch = P $clip 'patch' ''; room = P $clip 'room' ''; camera = P $clip 'camera' 'orbit'; view = P $clip 'view' 'saal'
        seconds = $seconds; start = P $clip 'start' 0; tail = P $clip 'tail' 4; tempo = $tempo
        output = P $clip 'output' 'binaural'; ears = P $clip 'ears' 'camera'; fps = $fps; ph = [bool]$Placeholder; pre = $pre; look = 2
    }
    if ($takeName) { $desc.take = $takeName }
    $midiFile = $null
    if ($midi -is [string] -and $midi) {
        $midiFile = if ([IO.Path]::IsPathRooted($midi)) { $midi } else { Join-Path $MidiDir $midi }
        if (-not (Test-Path $midiFile)) { throw "clip $($clip.id): MIDI file not found: $midiFile" }
        $desc.midiStamp = (Get-Item $midiFile).LastWriteTimeUtc.Ticks
    }
    $take = $null
    if ($takeName) {
        $take = Find-Take $takeName
        if ($take) {
            # the performance as recorded: its own patch, room and notes; picture from the start, no fades
            $desc.takeStamp = $take.LastWriteTimeUtc.Ticks
            $pre = 0.0; $len = $seconds; $desc.pre = 0.0
            $desc.camera = [string](P $clip 'take_camera' 'performed')
            $desc.room = [string](P $clip 'take_room' '')
            $desc.patch = ''; $desc.bes = ''
            $desc.takeSound = [string](P $clip 'take_sound' 'auto')
        }
        elseif (P $clip 'camera' $null) {
            # not performed yet: the camera preset stands in, and the film is rendered again once the take is there
            Write-Host ("  clip {0}: take '{1}' not recorded yet - camera '{2}' stands in" -f $clip.id, $takeName, $clip.camera)
            $desc.takeMissing = $true
        } elseif (-not $Placeholder) { throw "clip $($clip.id): the performed take '$takeName' is not recorded yet (a .rysumtake in $Takes). Record it (F9 in the 3D view), or use -Placeholder." }
    }
    $key = Hash (($desc | ConvertTo-Json -Compress))
    $dir = Join-Path $Out "clips\$key"
    New-Item -ItemType Directory -Force $dir | Out-Null
    $wav = Join-Path $dir 'clip.wav'

    # the MIDI (always: its note-on times drive the effects, also for placeholders)
    $onsetFile = Join-Path $dir 'onsets.json'
    $planWav = $null
    if ($take) {
        $infoFile = Join-Path $dir 'take.json'
        $ti = if (Test-Path $infoFile) { Get-Content -Raw $infoFile | ConvertFrom-Json } else {
            $x = Take-Info $take; Write-Utf8 $infoFile ($x | ConvertTo-Json -Depth 10); $x }
        # the sound: the take's own notes, or (a take without notes, "take_sound": "plan") the plan's music,
        # rendered as for the stand-in and laid under the performed picture
        $planSound = switch ($desc.takeSound) { 'plan' { $true } 'take' { $false } default { ([int](P $ti 'notes' 0) -eq 0) -and [bool]$midi } }
        if ($planSound) {
            $fbClip = ($clip | ConvertTo-Json -Depth 30) | ConvertFrom-Json
            $fbClip.PSObject.Properties.Remove('take')
            if (-not (P $fbClip 'camera' $null)) { $fbClip | Add-Member -NotePropertyName camera -NotePropertyValue 'front' }
            Write-Host ("  clip {0}: the plan's music under the take" -f $clip.id)
            $fbc = Get-Clip $fbClip $fmts $pl
            $planWav = Join-Path $dir 'plan.wav'
            if ($Force -or -not (Test-Path $planWav)) {
                Run-Ffmpeg @('-ss', (N $fbc.offset), '-i', $fbc.wav, '-c:a', 'pcm_f32le', $planWav) "clip $($clip.id): the plan's music"
            }
            $onsets = @($fbc.onsets | ForEach-Object { $_ - $fbc.offset } | Where-Object { $_ -ge 0 })
        } else {
            # effects synced to "notes" fall on the take's acts (grabs, throws, knocks)
            $onsets = @(@(P $ti 'acts' @()) | ForEach-Object { [double]$_.t })
        }
    } elseif ($midi -and -not ($midi -is [string])) {
        if (-not (Test-Path (Join-Path $dir 'clip.mid')) -or -not (Test-Path $onsetFile)) {
            $m = ($midi | ConvertTo-Json -Depth 20) | ConvertFrom-Json
            # (--tempo stretches the silence too: written shorter, it lasts $pre seconds)
            $m | Add-Member -NotePropertyName preroll -NotePropertyValue ($pre * $tf) -Force
            $spec = Join-Path $dir 'midi.json'
            Write-Utf8 $spec ($m | ConvertTo-Json -Depth 20)
            Run-Py @((Join-Path $PSScriptRoot 'make_clip_midi.py'), $spec, (Join-Path $dir 'clip.mid')) "clip $($clip.id): MIDI"
            Move-Item -Force (Join-Path $dir 'clip.mid.onsets.json') $onsetFile
        }
        $midiFile = Join-Path $dir 'clip.mid'
    } elseif ($midiFile -and -not (Test-Path $onsetFile)) {
        Run-Py @($glitchPy, 'onsets', $midiFile, $onsetFile) "clip $($clip.id): note times"
    }
    if (-not $take) { $onsets = @() }
    if (-not $take -and (Test-Path $onsetFile)) { $onsets = @((Get-Content -Raw $onsetFile | ConvertFrom-Json) | ForEach-Object { [double]$_ / $tf }) }

    $missing = @($fmts | Where-Object { $Force -or -not (Test-Path (Join-Path $dir "clip_$_.video.mp4")) })
    if ($missing.Count -gt 0 -or -not (Test-Path $wav)) {
        if ($missing.Count -eq 0) { $missing = @($fmts[0]) }
        if ($Placeholder) {
            Write-Host ("  clip {0}: placeholder, {1} s" -f $clip.id, $len)
            $what = if ($takeName) { "TAKE $takeName" } else { "{0}  {1}  {2}" -f (P $clip 'room' ''), (P $clip 'camera' ''), (P $clip 'view' 'saal') }
            Write-Utf8 (Join-Path $dir 'label.txt') ("PLATZHALTER  " + $clip.id + "`n" + $what)
            Copy-Item (Join-Path $repo $style.fonts.roman.file) (Join-Path $dir 'font.ttf') -Force
            Push-Location $dir
            try {
                $hue = [Convert]::ToInt32((Hash $clip.id).Substring(0, 2), 16) * 360 / 255
                foreach ($f in $missing) {
                    $fw, $fh = $formatSize[$f]
                    Run-Ffmpeg @('-f', 'lavfi', '-i', "testsrc2=s=${fw}x${fh}:r=${fps}:d=$(N $len)",
                        '-vf', "hue=h=$(N $hue):s=0.6,drawtext=fontfile=font.ttf:textfile=label.txt:fontsize=$([int]($fw/16)):fontcolor=white:box=1:boxcolor=black@0.6:boxborderw=20:x=(w-text_w)/2:y=(h-text_h)/2",
                        '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '23', '-pix_fmt', 'yuv420p', "clip_$f.video.mp4") "placeholder $($clip.id)"
                }
                # a click on every note-on, so effects synced to the notes can be checked by ear
                $tone = if ($onsets.Count -gt 0) {
                    $e = ($onsets | ForEach-Object { "between(t,$(N $_),$(N ($_ + 0.08)))" }) -join '+'
                    "aevalsrc='0.25*sin(2*PI*220*t)+0.5*sin(2*PI*880*t)*gt($e,0)':s=48000:d=$(N $len)"
                } else { "sine=f=220:d=$(N $len):r=48000" }
                Run-Ffmpeg @('-f', 'lavfi', '-i', $tone, '-af', 'volume=-14dB,aformat=channel_layouts=stereo', '-ar', '48000', 'clip.wav') "placeholder sound $($clip.id)"
            } finally { Pop-Location }
        } else {
            if (-not (Test-Path $Exe)) { throw "RysumVideo.exe not found at $Exe - build it (cmake --build plugin/build-dev2 --config Release --target RysumVideo) or use -Placeholder" }
            $a = @('--samples', $Samples, '--out', $dir, '--name', 'clip', '--formats', ($missing -join ','), '--fps', $fps,
                   '--view', $desc.view, '--seconds', (N $len), '--tail', (N ([double]$desc.tail)),
                   '--output', $desc.output, '--ears', $desc.ears, '--ffmpeg', $ffmpeg.Source, '--crf', '16', '--fade', '0,0')
            $a += @('--camera', $desc.camera)
            if ($take) { $a += @('--take', $take.FullName) }
            elseif ($midiFile) { $a += @('--midi', $midiFile) }
            if ($take) { }
            elseif ($bes -is [string] -and $bes) { $a += @('--besetzung', (Join-Path $repo $bes)) }
            elseif ($bes) {
                $bf = Join-Path $dir 'besetzung.json'
                Write-Utf8 $bf ($bes | ConvertTo-Json -Depth 20)
                $a += @('--besetzung', $bf)
            }
            if ($desc.patch) { $a += @('--patch', $desc.patch) }
            if ($desc.room) { $a += @('--room', $desc.room) }
            if ([double]$desc.start -gt 0) { $a += @('--start', (N ([double]$desc.start))) }
            if ($tempo -gt 0 -and -not $take) { $a += @('--tempo', (N $tempo)) }
            Write-Host ("  clip {0}: rendering {1} s ({2}) ..." -f $clip.id, $len, ($missing -join ', '))
            $log = & (Get-RunExe) @a 2>&1
            if ($LASTEXITCODE -ne 0) { $log | Write-Host; throw "RysumVideo failed on clip $($clip.id)" }
            [IO.File]::WriteAllLines((Join-Path $dir 'render.log'), [string[]]$log, $utf8)
            $log | Where-Object { $_ -match '^(patch|room|stage|took|  voice)' } | ForEach-Object { Write-Host "    $_" }
        }
    } else {
        Write-Host ("  clip {0}: from the cache" -f $clip.id)
    }
    $v = @{}
    foreach ($f in $fmts) { $v[$f] = Join-Path $dir "clip_$f.video.mp4" }
    if ($planWav) { $wav = $planWav }
    return @{ video = $v; wav = $wav; seconds = $seconds; offset = $pre; onsets = $onsets }
}

# ---------------------------------------------------------------------------------------------------------
# the text of a film as an ASS file in the Rysum style (captions, voice subtitles, title cards)
function Write-Ass([string] $path, [int] $W, [int] $H, $caps, $subBottom) {
    $short = [Math]::Min($W, $H)
    $tall = $H -gt $W
    $ink = Hex-Of 'ink'
    $sb = New-Object Text.StringBuilder
    [void]$sb.AppendLine("[Script Info]`nScriptType: v4.00+`nPlayResX: $W`nPlayResY: $H`nWrapStyle: 0`nScaledBorderAndShadow: yes`n")
    [void]$sb.AppendLine('[V4+ Styles]')
    [void]$sb.AppendLine('Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding')
    $margin = [int]($W * 0.08)
    foreach ($sp in $style.styles.PSObject.Properties) {
        $s = $sp.Value
        $font = $style.fonts.($s.font)
        $size = [int]([double]$s.size * $short)
        $prim = Ass-Color (Hex-Of $s.color)
        $italic = if ($font.italic) { -1 } else { 0 }
        $plate = P $s 'plate' $null
        if ($plate) {
            $bs = 3; $outl = [int]($size * 0.28); $oc = Ass-Color (Hex-Of $plate)
        } else {
            $bs = 1; $outl = [int]([Math]::Max(2, $size * 0.10)); $oc = Ass-Color (Hex-Of (P $s 'halo' 'bg')) 80
        }
        [void]$sb.AppendLine(("Style: {0},{1},{2},{3},{3},{4},&H00000000,0,{5},0,0,100,100,{6},0,{7},{8},0,8,{9},{9},0,1" -f $sp.Name, $font.family, $size, $prim, $oc, $italic, [int]($size * 0.02), $bs, $outl, $margin))
    }
    [void]$sb.AppendLine("`n[Events]")
    [void]$sb.AppendLine('Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text')
    $fade = [int](P $style 'fade_ms' 280)
    $blur = [int](P $style 'halo_blur' 6)
    foreach ($c in $caps) {
        if (-not $c.text) { continue }
        $st = $style.styles.($c.style)
        if (-not $st) { throw "unknown caption style '$($c.style)' (see rysum-style.json)" }
        $size = [double]$st.size * $short
        $x = $W / 2
        $an = 8
        switch ($c.pos) {
            'top'    { $y = if ($tall) { $H * 0.10 } else { $H * 0.08 } }
            'center' { $an = 5; $y = $H / 2 }
            'below'  { $y = $H * 0.56 }
            'lower'  { $an = 2; $y = if ($tall) { $H * 0.64 } else { $H * 0.84 } }
            'sub'    { $an = 2; $y = if ($subBottom) { $H * [double]$subBottom } elseif ($tall) { $H * 0.73 } else { $H * 0.92 } }
            default  { $y = if ($tall) { $H * 0.22 } else { $H * 0.12 } }   # upper
        }
        if ((P $st 'align' '') -eq 'left') { $x = $margin; $an = if ($an -eq 2) { 1 } elseif ($an -eq 5) { 4 } else { 7 } }
        $text = Ass-Text $c.text
        $ini = P $st 'initial' $null
        if ($ini -and $c.initial -ne $false) {
            $m = [regex]::Match($text, '\p{L}')
            if ($m.Success) {
                $i = $m.Index
                $text = $text.Substring(0, $i) + '{\c' + (Ass-Color (Hex-Of $ini)) + '}' + $text.Substring($i, 1) + '{\c' + (Ass-Color (Hex-Of $st.color)) + '}' + $text.Substring($i + 1)
            }
        }
        $tags = '{\an' + $an + '\pos(' + [int]$x + ',' + [int]$y + ')\fad(' + $fade + ',' + $fade + ')'
        if (-not (P $st 'plate' $null)) { $tags += '\blur' + $blur }
        $tags += '}'
        [void]$sb.AppendLine(("Dialogue: 1,{0},{1},{2},,0,0,0,,{3}{4}" -f (Ass-Time $c.t), (Ass-Time ($c.t + $c.d)), $c.style, $tags, $text))
        $rule = P $st 'rule' $null
        if ($rule) {
            # a thin rubric rule under the line (the lower third)
            $rl = [int]($W * 0.22); $rt = [int][Math]::Max(2, $size * 0.06); $ry = [int]($y + $size * 0.35)
            $rx = if ((P $st 'align' '') -eq 'left') { $margin } else { [int]($x - $rl / 2) }
            [void]$sb.AppendLine(("Dialogue: 0,{0},{1},{2},,0,0,0,,{{\an7\pos({3},{4})\fad({5},{5})\bord0\shad0\c{6}\p1}}m 0 0 l {7} 0 l {7} {8} l 0 {8}{{\p0}}" -f (Ass-Time $c.t), (Ass-Time ($c.t + $c.d)), $c.style, $rx, $ry, $fade, (Ass-Color (Hex-Of $rule)), $rl, $rt))
        }
    }
    Write-Utf8 $path $sb.ToString()
}

# a list of windows [a, b] from an effect: its own window, or one pulse per note attack inside it
function Effect-Windows($e, $onsets, [double] $total) {
    $t = [double](P $e 't' 0); $d = [double](P $e 'd' 1)
    $wins = @()
    if ((P $e 'sync' '') -eq 'notes') {
        $pulse = [double](P $e 'pulse' 0.15); $lead = [double](P $e 'lead' 0)
        foreach ($o in $onsets) { if ($o -ge $t -and $o -lt $t + $d) { $wins += , @(([Math]::Max(0.0, $o - $lead)), ([Math]::Min($total, $o + $pulse))) } }
    } else { $wins += , @($t, ([Math]::Min($total, $t + $d))) }
    # (pulses that touch become one window)
    $merged = @()
    foreach ($w0 in @($wins | Sort-Object { $_[0] })) {
        if ($merged.Count -gt 0 -and $w0[0] -le $merged[$merged.Count - 1][1]) {
            $merged[$merged.Count - 1][1] = [Math]::Max($merged[$merged.Count - 1][1], $w0[1])
        } else { $merged += , @($w0[0], $w0[1]) }
    }
    return , $merged
}
function Enable-Expr($wins) { return (($wins | ForEach-Object { "between(t,$(N $_[0]),$(N $_[1]))" }) -join '+') }

$segTypes = @('mosh', 'pixelsort', 'crush', 'stutter')
$filterTypes = @('rgbsplit', 'tear', 'scanlines', 'trails', 'flash')

# the default length of a transition: a whip is quick
function Tdur-Default([string] $tr) { if ($tr -like 'whip*') { return 0.22 } else { return 0.5 } }

# a shot's length on the film: a card's d, or out - in at its speed
function Shot-Len($s) {
    if (P $s 'card' $null) { return [double](P $s 'd' 2.5) }
    return ([double]$s.out - [double]$s.in) / [double](P $s 'speed' 1.0)
}

# a multicam shot cut into shots: the same stretch of music, cut between clips (the same MIDI from other
# cameras or rooms) on the note attacks of its first clip, or every "cut" seconds. "every" takes every
# n-th attack, "min" is the shortest shot, "zoom" a list of punch-ins that cycles with the cuts.
function Expand-Multicam($s, $clips) {
    $ids = @($s.multicam)
    $a = [double]$s.in; $b = [double]$s.out
    $cutSpec = P $s 'cut' 'notes'
    $min = [double](P $s 'min' 0.35)
    $cuts = @()
    if ($cutSpec -eq 'notes') {
        $c0 = $clips[$ids[0]]
        $every = [int](P $s 'every' 1)
        $k = 0
        foreach ($o in @($c0.onsets | Sort-Object)) {
            $rel = $o - $c0.offset
            if ($rel -le $a + 0.05 -or $rel -ge $b - 0.05) { continue }
            if (($k++ % $every) -ne 0) { continue }
            $cuts += $rel
        }
    } else {
        for ($x = $a + [double]$cutSpec; $x -lt $b - 0.05; $x += [double]$cutSpec) { $cuts += $x }
    }
    $edges = @($a); foreach ($x in $cuts) { if ($x - $edges[-1] -ge $min) { $edges += $x } }
    if ($b - $edges[-1] -lt $min -and $edges.Count -gt 1) { $edges = $edges[0..($edges.Count - 2)] }
    $edges += $b
    $zooms = @(P $s 'zoom' @(1.0))
    $out = @()
    for ($k = 0; $k -lt $edges.Count - 1; $k++) {
        $sh = [ordered]@{ clip = $ids[$k % $ids.Count]; in = $edges[$k]; out = $edges[$k + 1]; zoom = [double]$zooms[$k % $zooms.Count] }
        if ($k -eq 0) { foreach ($n in @('transition', 'tdur', 'bloom')) { if ($null -ne (P $s $n $null)) { $sh[$n] = P $s $n } } }
        else { $sh.transition = [string](P $s 'inner' 'cut') }
        $g = P $s 'organ_db' $null; if ($null -ne $g) { $sh.organ_db = $g }
        $out += [pscustomobject]$sh
    }
    return $out
}

# ---------------------------------------------------------------------------------------------------------
foreach ($planFile in $plans) {
    $pl = (Get-Content -Raw -Encoding UTF8 $planFile) | ConvertFrom-Json
    $id = $pl.id
    $fps = [int](P $pl 'fps' 30)
    $fmts = if ($Formats) { $Formats } else { @(P $pl 'formats' @('vertical')) }
    $slots = @(P $pl 'voiceover' @())
    $vodir = Join-Path $Voice $id

    # the timeline: shots one after the other; a dissolve lets the next shot begin its length earlier
    $shots = @($pl.shots)
    $starts = @(); $t = 0.0
    for ($i = 0; $i -lt $shots.Count; $i++) {
        $s = $shots[$i]
        $len = Shot-Len $s
        $tr = [string](P $s 'transition' 'cut')
        $td = if ($i -gt 0 -and $tr -ne 'cut' -and $tr -ne 'mosh') { [double](P $s 'tdur' (Tdur-Default $tr)) } else { 0.0 }
        $t -= $td
        $starts += $t
        $t += $len
    }
    $total = $t

    # the recording sheet: voice lines, and the takes to perform
    if ($Sheet) {
        Write-Host ("{0}  ({1:N1} s, voice: {2})" -f $id, $total, $Lang)
        foreach ($c in @($pl.clips | Where-Object { P $_ 'take' $null })) {
            $tk = Find-Take $c.take
            $state = if ($tk) { 'recorded' } else { 'missing' }
            if ($tk -and -not $Placeholder) {
                # its acts with their times, to set the effects' "t" to
                try {
                    $ti = Take-Info $tk
                    $acts = @(@(P $ti 'acts' @()) | ForEach-Object { "{0} {1:N2} s" -f $_.act, [double]$_.t }) -join ', '
                    Write-Host ("  take {0}: {1:N1} s, {2} notes; {3}" -f $c.take, [double]$ti.seconds, $ti.notes, $(if ($acts) { $acts } else { 'no acts' }))
                } catch { Write-Warning $_ }
            }
            Write-Host ("  take {0,-28} {1,5:N0} s  {2,-8} {3}" -f $c.take, [double](P $c 'seconds' 10), $state, $(if ($tk) { $tk.FullName } else { "$Takes\$($c.take).rysumtake (F9 in the 3D view)" }))
        }
        foreach ($s in $slots) {
            $f = Join-Path $vodir ("{0}_{1}.wav" -f $Lang, $s.slot)
            $state = if (Test-Path $f) { 'recorded' } else { 'missing' }
            Write-Host ("  voice {0}  at {1,5:N1} s  max {2,4:N1} s  {3,-8} {4}" -f $s.slot, [double]$s.t, [double]$s.max, $state, $f)
            Write-Host ("      ""{0}""" -f (Text-Of $s.text))
        }
        continue
    }

    Write-Host ("== {0}: {1:N1} s, {2}, voice {3}" -f $id, $total, ($fmts -join ', '), $Lang)
    $clips = @{}
    foreach ($c in $pl.clips) { $clips[$c.id] = Get-Clip $c $fmts $pl }
    # multicam shots cut into their shots (the film's length stays the same)
    if (@($shots | Where-Object { P $_ 'multicam' $null }).Count -gt 0) {
        $ex = @()
        foreach ($s in $shots) { if (P $s 'multicam' $null) { $ex += @(Expand-Multicam $s $clips) } else { $ex += $s } }
        $shots = $ex
        $starts = @(); $t = 0.0
        for ($i = 0; $i -lt $shots.Count; $i++) {
            $tr = [string](P $shots[$i] 'transition' 'cut')
            $td = if ($i -gt 0 -and $tr -ne 'cut' -and $tr -ne 'mosh') { [double](P $shots[$i] 'tdur' (Tdur-Default $tr)) } else { 0.0 }
            $t -= $td; $starts += $t; $t += Shot-Len $shots[$i]
        }
        Write-Host ("  multicam: {0} shots" -f $shots.Count)
    }
    foreach ($s in $shots) {
        if (P $s 'card' $null) { continue }
        $c = $clips[$s.clip]
        if (-not $c) { throw "shot uses unknown clip '$($s.clip)'" }
        if ([double]$s.out -gt $c.seconds + 0.01) { throw "shot of clip $($s.clip) ends at $($s.out) s, the clip is $($c.seconds) s" }
    }

    # the note attacks on the film's timeline (for effects with "sync": "notes")
    $onsets = New-Object Collections.Generic.List[double]
    for ($i = 0; $i -lt $shots.Count; $i++) {
        $s = $shots[$i]
        if (P $s 'card' $null) { continue }
        $c = $clips[$s.clip]
        foreach ($o in $c.onsets) {
            $rel = $o - $c.offset
            if ($rel -ge [double]$s.in -and $rel -lt [double]$s.out) { $onsets.Add($starts[$i] + ($rel - [double]$s.in) / [double](P $s 'speed' 1.0)) }
        }
    }
    $onsets = @($onsets | Sort-Object -Unique)
    $wk0 = Join-Path $Out "work\$id"; New-Item -ItemType Directory -Force $wk0 | Out-Null
    Write-Utf8 (Join-Path $wk0 'onsets.txt') (($onsets | ForEach-Object { N $_ }) -join "`n")

    # the effects: the plan's own, and a datamosh at every "mosh" cut
    $effects = New-Object Collections.Generic.List[object]
    if (-not $NoEffects) {
        foreach ($e in @(P $pl 'effects' @())) { $effects.Add($e) }
        for ($i = 1; $i -lt $shots.Count; $i++) {
            if ((P $shots[$i] 'transition' 'cut') -eq 'mosh') {
                $md = [double](P $shots[$i] 'tdur' 1.5)
                $effects.Add([pscustomobject]@{ type = 'mosh'; t = ([Math]::Max(0.0, $starts[$i] - 0.4)); d = (0.4 + $md); cut = $starts[$i]; bloom = (P $shots[$i] 'bloom' 0) })
            }
            if ((P $shots[$i] 'transition' 'cut') -like 'whip*') {
                $wd = [double](P $shots[$i] 'tdur' 0.22)
                $effects.Add([pscustomobject]@{ type = 'rgbsplit'; t = $starts[$i] - 0.04; d = $wd + 0.08; amount = 22 })
            }
        }
    }

    # the voiceover takes that exist
    $voTakes = @()
    $missingTakes = @()
    foreach ($s in $slots) {
        $f = $null
        if (-not $Draft) {
            foreach ($ext in @('wav', 'flac', 'mp3', 'm4a')) {
                $c = Join-Path $vodir ("{0}_{1}.{2}" -f $Lang, $s.slot, $ext)
                if (Test-Path $c) { $f = $c; break }
            }
        }
        if ($f) {
            $d = Duration $f
            if ($d -gt [double]$s.max + 0.25) { Write-Warning ("take {0} is {1:N1} s, its slot {2:N1} s - it runs into what follows" -f (Split-Path -Leaf $f), $d, [double]$s.max) }
            $voTakes += @{ slot = $s; file = $f; dur = $d }
        } else { $missingTakes += $s }
    }
    $isDraft = ($slots.Count -gt 0 -and $missingTakes.Count -gt 0)
    if ($isDraft -and -not $Draft) { Write-Host ("  no take for slot(s) {0} in {1}: draft" -f (($missingTakes | ForEach-Object { $_.slot }) -join ', '), $vodir) }

    $duckDb = [double](P (P $pl 'duck') 'db' -14)
    $duckFade = [double](P (P $pl 'duck') 'fade' 0.35)
    $voDb = [double](P $pl 'voice_db' 0)
    $fadeIn = [double](P $pl 'fade_in' 0.3)
    $fadeOut = [double](P $pl 'fade_out' 1.0)
    $lufs = [double](P $pl 'loudness' -14)
    $grain = [double](P $pl 'grain' (P $style 'grain' 0))
    $cardColor = (Hex-Of (P $style.card 'color' 'bg')).TrimStart('#')
    $cardGrain = [double](P $style.card 'grain' 14)

    $work = Join-Path $Out "work\$id"
    New-Item -ItemType Directory -Force $work | Out-Null
    $fontDir = Join-Path $work 'fonts'
    New-Item -ItemType Directory -Force $fontDir | Out-Null
    foreach ($fp in $style.fonts.PSObject.Properties) { Copy-Item (Join-Path $repo $fp.Value.file) $fontDir -Force }
    $final = Join-Path $Out $id
    New-Item -ItemType Directory -Force $final | Out-Null

    # subtitles for the platforms' own caption tracks (the voice lines at their slots)
    if ($slots.Count -gt 0) {
        $srt = New-Object Text.StringBuilder
        $k = 1
        foreach ($s in $slots) {
            $a = [double]$s.t; $b = $a + [double]$s.max
            $fmtT = { param($x) $ts = [TimeSpan]::FromSeconds($x); '{0:00}:{1:00}:{2:00},{3:000}' -f [int][Math]::Floor($ts.TotalHours), $ts.Minutes, $ts.Seconds, $ts.Milliseconds }
            [void]$srt.AppendLine($k); [void]$srt.AppendLine(("{0} --> {1}" -f (& $fmtT $a), (& $fmtT $b))); [void]$srt.AppendLine((Text-Of $s.text)); [void]$srt.AppendLine('')
            $k++
        }
        Write-Utf8 (Join-Path $final "${id}_$Lang.srt") $srt.ToString()
    }

    # the text: captions, card texts, and the voice lines as subtitles
    $caps = @()
    foreach ($c in @(P $pl 'captions' @())) { $caps += @{ t = [double]$c.t; d = [double]$c.d; text = (Text-Of $c.text); pos = (P $c 'pos' 'upper'); style = (P $c 'style' 'line'); initial = (P $c 'initial' $true) } }
    for ($i = 0; $i -lt $shots.Count; $i++) {
        $card = P $shots[$i] 'card' $null
        if (-not $card) { continue }
        $cd = [double](P $shots[$i] 'd' 2.5)
        $caps += @{ t = $starts[$i] + 0.15; d = $cd - 0.3; text = (Text-Of (P $card 'text' '')); pos = (P $card 'pos' 'center'); style = (P $card 'style' 'title'); initial = $true }
        if (P $card 'sub' $null) { $caps += @{ t = $starts[$i] + 0.45; d = $cd - 0.6; text = (Text-Of $card.sub); pos = 'below'; style = (P $card 'sub_style' 'small'); initial = $false } }
    }
    $subsOn = -not $NoSubtitles -and ($isDraft -or [bool](P $pl 'subtitles' $true))
    if ($subsOn) { foreach ($s in $slots) { $caps += @{ t = [double]$s.t; d = [double]$s.max; text = (Text-Of $s.text); pos = 'sub'; style = 'sub'; initial = $false } } }

    foreach ($fmt in $fmts) {
        $W, $H = $formatSize[$fmt]
        # ---- 1. the timeline ------------------------------------------------------------------------
        $inputs = @()
        $nIn = 0
        $g = New-Object Text.StringBuilder
        for ($i = 0; $i -lt $shots.Count; $i++) {
            $s = $shots[$i]
            $card = P $s 'card' $null
            if ($card) {
                $cd = [double](P $s 'd' 2.5)
                $inputs += @('-f', 'lavfi', '-i', "color=c=0x${cardColor}:s=${W}x${H}:r=${fps}:d=$(N $cd)", '-f', 'lavfi', '-i', "anullsrc=r=48000:cl=stereo:d=$(N $cd)")
                [void]$g.AppendLine(("[{0}:v]format=yuv420p,noise=alls={1}:allf=t:all_seed={2},setsar=1,settb=AVTB[v{3}];" -f $nIn, [int]$cardGrain, ((Seed-Of "$id card $i") % 100000), $i))
                [void]$g.AppendLine(("[{0}:a]aformat=sample_fmts=fltp:channel_layouts=stereo[a{1}];" -f ($nIn + 1), $i))
                $nIn += 2
                continue
            }
            $c = $clips[$s.clip]
            $inputs += @('-i', $c.video[$fmt], '-i', $c.wav)
            $gain = [double](P $s 'organ_db' 0)
            $len = Shot-Len $s
            $sp = [double](P $s 'speed' 1.0)
            $z = [double](P $s 'zoom' 1.0)
            # (a punch-in: the middle of the frame, cropped and scaled back up)
            $zf = if ($z -gt 1.001) { ",crop=iw/$(N $z):ih/$(N $z)" } else { '' }
            $spv = if ([Math]::Abs($sp - 1) -gt 0.001) { ",setpts=PTS/$(N $sp)" } else { '' }
            $spa = if ([Math]::Abs($sp - 1) -gt 0.001) { ",atempo=$(N $sp)" } else { '' }
            [void]$g.AppendLine(("[{0}:v]trim=start={1}:end={2},setpts=PTS-STARTPTS{7}{8},fps={3},scale={4}:{5},setsar=1,format=yuv420p,settb=AVTB,trim=end={9}[v{6}];" -f $nIn, (N ([double]$s.in + $c.offset)), (N ([double]$s.out + $c.offset)), $fps, $W, $H, $i, $spv, $zf, (N $len)))
            [void]$g.AppendLine(("[{0}:a]atrim=start={1}:end={2},asetpts=PTS-STARTPTS{6},aresample=48000,aformat=sample_fmts=fltp:channel_layouts=stereo,volume={3}dB,afade=t=in:d=0.01,afade=t=out:st={4}:d=0.01[a{5}];" -f ($nIn + 1), (N ([double]$s.in + $c.offset)), (N ([double]$s.out + $c.offset)), (N $gain), (N ($len - 0.01)), $i, $spa))
            $nIn += 2
        }
        # joined: a cut (or a mosh cut) is a concat, anything else an xfade of that name ("dissolve" = fade)
        $vacc = 'v0'; $aacc = 'a0'
        $accLen = Shot-Len $shots[0]
        for ($i = 1; $i -lt $shots.Count; $i++) {
            $tr = [string](P $shots[$i] 'transition' 'cut')
            $len = Shot-Len $shots[$i]
            if ($tr -eq 'cut' -or $tr -eq 'mosh') {
                [void]$g.AppendLine(("[{0}][v{1}]concat=n=2:v=1:a=0[vj{1}];[{2}][a{1}]concat=n=2:v=0:a=1[aj{1}];" -f $vacc, $i, $aacc))
                $accLen += $len
            } else {
                $td = [double](P $shots[$i] 'tdur' (Tdur-Default $tr))
                $xf = switch ($tr) { 'dissolve' { 'fade' } 'black' { 'fadeblack' } 'white' { 'fadewhite' } 'whip' { 'slideleft' } 'whipright' { 'slideright' } 'whipup' { 'slideup' } 'zoom' { 'zoomin' } default { $tr } }
                [void]$g.AppendLine(("[{0}][v{1}]xfade=transition={2}:duration={3}:offset={4}[vj{1}];[{5}][a{1}]acrossfade=d={3}[aj{1}];" -f $vacc, $i, $xf, (N $td), (N ($accLen - $td)), $aacc))
                $accLen += $len - $td
            }
            $vacc = "vj$i"; $aacc = "aj$i"
        }
        # the organ ducked under every voice slot (from the plan, so draft and final sound alike)
        if ($slots.Count -gt 0 -and $duckDb -ne 0) {
            $ramps = @()
            foreach ($s in $slots) {
                $a = [double]$s.t; $b = $a + [double]$s.max
                $ramps += ("clip((t-{0})/{2},0,1)*clip(({1}-t)/{2},0,1)" -f (N ($a - $duckFade)), (N ($b + $duckFade)), (N $duckFade))
            }
            $m = $ramps[0]
            for ($r = 1; $r -lt $ramps.Count; $r++) { $m = "max($m,$($ramps[$r]))" }
            [void]$g.AppendLine(("[{0}]volume='pow(10,{1}*{2}/20)':eval=frame[organ];" -f $aacc, (N $duckDb), $m))
        } else { [void]$g.AppendLine(("[{0}]anull[organ];" -f $aacc)) }
        $mixIn = '[organ]'; $n = 1
        for ($j = 0; $j -lt $voTakes.Count; $j++) {
            $tk = $voTakes[$j]
            $inputs += @('-i', $tk.file)
            $ms = [int]([double]$tk.slot.t * 1000)
            [void]$g.AppendLine(("[{0}:a]aresample=48000,aformat=sample_fmts=fltp:channel_layouts=stereo,highpass=f=80,acompressor=threshold=-20dB:ratio=3:attack=5:release=120,volume={1}dB,adelay={2}|{2}[vo{3}];" -f $nIn, (N $voDb), $ms, $j))
            $nIn++
            $mixIn += "[vo$j]"; $n++
        }
        if ($n -gt 1) { [void]$g.AppendLine(("{0}amix=inputs={1}:normalize=0:duration=first[mix];" -f $mixIn, $n)) }
        else { [void]$g.AppendLine('[organ]anull[mix];') }
        [void]$g.AppendLine(("[mix]loudnorm=I={0}:TP=-1.5:LRA=11,aresample=48000,afade=t=in:d={1},afade=t=out:st={2}:d={3},atrim=end={4}[aout];" -f (N $lufs), (N ([Math]::Max($fadeIn, 0.01))), (N ($total - $fadeOut)), (N ([Math]::Max($fadeOut, 0.01))), (N $total)))
        [void]$g.AppendLine(("[{0}]trim=end={1}[vtl]" -f $vacc, (N $total)))
        $graphA = Join-Path $work "graph_timeline_$fmt.txt"
        Write-Utf8 $graphA $g.ToString()
        $timeline = Join-Path $work "timeline_$fmt.mkv"
        Push-Location $work
        try {
            Run-Ffmpeg ($inputs + @('-/filter_complex', $graphA, '-map', '[vtl]', '-map', '[aout]', '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '12',
                '-pix_fmt', 'yuv420p', '-r', $fps, '-c:a', 'flac', '-t', (N $total), $timeline)) "$id $fmt timeline"
        } finally { Pop-Location }

        # ---- 2. effects on windows of the film (each replaced by its processed copy) ------------------
        $frames = [int][Math]::Round($total * $fps)
        $segs = @()
        $ei = 0
        foreach ($e in $effects) {
            $ei++
            if ($segTypes -notcontains $e.type) { continue }
            foreach ($win in (Effect-Windows $e $onsets $total)) {
                $fa = [int][Math]::Round($win[0] * $fps); $fb = [int][Math]::Min([double]$frames, [Math]::Round($win[1] * $fps))
                if ($fb - $fa -lt 2) { continue }
                $segs += @{ e = $e; fa = $fa; fb = $fb; n = $ei }
            }
        }
        $segs = @($segs | Sort-Object { $_.fa })
        $kept = @(); $lastB = 0
        foreach ($sg in $segs) {
            if ($sg.fa -lt $lastB) { Write-Warning ("effect {0} at {1:N2} s overlaps another; left out" -f $sg.e.type, ($sg.fa / $fps)); continue }
            $kept += $sg; $lastB = $sg.fb
        }
        $video = $timeline
        if ($kept.Count -gt 0) {
            $parts = @(); $k = 0; $pos = 0
            $sIn = @('-i', $timeline); $sg2 = New-Object Text.StringBuilder; $labels = ''
            foreach ($sg in $kept) {
                $k++
                $e = $sg.e
                $seed = [int](P $e 'seed' ((Seed-Of "$id $($sg.n) $($sg.fa)") % 100000))
                $segIn = Join-Path $work ("fx_{0}_{1}_in.mkv" -f $fmt, $k)
                $segOut = Join-Path $work ("fx_{0}_{1}.mkv" -f $fmt, $k)
                Run-Ffmpeg @('-i', $timeline, '-an', '-vf', "trim=start_frame=$($sg.fa):end_frame=$($sg.fb),setpts=PTS-STARTPTS", '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '12', '-pix_fmt', 'yuv420p', $segIn) "cut out $($e.type)"
                $nf = $sg.fb - $sg.fa
                Write-Host ("  {0}: {1} at {2:N2}-{3:N2} s" -f $fmt, $e.type, ($sg.fa / $fps), ($sg.fb / $fps))
                switch ($e.type) {
                    'mosh' {
                        $a = @($glitchPy, 'mosh', $segIn, $segOut, '--fps', $fps, '--q', [int](P $e 'q' 4))
                        $cut = P $e 'cut' $null
                        if ($null -ne $cut) { $a += @('--cuts', ([int][Math]::Round([double]$cut * $fps) - $sg.fa)) }
                        $bl = [int](P $e 'bloom' 0)
                        if ($bl -gt 0) {
                            $at = if ($null -ne $cut) { [int][Math]::Round([double]$cut * $fps) - $sg.fa + 3 } else { [int]($nf / 4) }
                            $a += @('--bloom', ("{0}:{1}" -f $at, $bl))
                        }
                        Run-Py $a 'datamosh'
                    }
                    'pixelsort' {
                        Run-Py @($glitchPy, 'pixelsort', $segIn, $segOut, '--fps', $fps, '--dir', (P $e 'dir' 'v'), '--lo', (N ([double](P $e 'lo' 0.25))),
                            '--hi', (N ([double](P $e 'hi' 0.85))), '--tint', (N ([double](P $e 'tint' 0.2))), '--scale', (N ([double](P $e 'scale' 0.5))), '--seed', $seed) 'pixel sort'
                    }
                    'crush' {
                        $blk = [int](P $e 'block' 2)
                        $mpg = Join-Path $work ("fx_{0}_{1}.mpg" -f $fmt, $k)
                        Run-Ffmpeg @('-i', $segIn, '-vf', "scale=iw/${blk}:ih/${blk}", '-c:v', 'mpeg2video', '-q:v', [int](P $e 'q' 31), '-g', '600', '-bf', '0', '-an', '-f', 'mpeg', $mpg) 'crush'
                        Run-Ffmpeg @('-i', $mpg, '-vf', "scale=${W}:${H}:flags=neighbor", '-frames:v', $nf, '-r', $fps, '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '12', '-pix_fmt', 'yuv420p', $segOut) 'crush back'
                    }
                    'stutter' {
                        $hold = [int](P $e 'hold' 4)
                        Run-Ffmpeg @('-i', $segIn, '-vf', "select='not(mod(n\,$hold))',fps=$fps", '-frames:v', $nf, '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '12', '-pix_fmt', 'yuv420p', $segOut) 'stutter'
                    }
                }
                $sIn += @('-i', $segOut)
                if ($sg.fa -gt $pos) {
                    [void]$sg2.Append(("[0:v]trim=start_frame={0}:end_frame={1},setpts=PTS-STARTPTS,setsar=1,format=yuv420p[p{2}a];" -f $pos, $sg.fa, $k)); $labels += "[p${k}a]"
                }
                [void]$sg2.Append(("[{0}:v]setpts=PTS-STARTPTS,fps={1},scale={2}:{3},setsar=1,format=yuv420p,trim=end_frame={4}[p{0}b];" -f $k, $fps, $W, $H, $nf)); $labels += "[p${k}b]"
                $pos = $sg.fb
            }
            if ($pos -lt $frames) { [void]$sg2.Append(("[0:v]trim=start_frame={0},setpts=PTS-STARTPTS,setsar=1,format=yuv420p[pend];" -f $pos)); $labels += '[pend]' }
            $cnt = ([regex]::Matches($labels, '\[')).Count
            [void]$sg2.Append(("{0}concat=n={1}:v=1:a=0[vfx]" -f $labels, $cnt))
            $graphB = Join-Path $work "graph_fx_$fmt.txt"
            Write-Utf8 $graphB $sg2.ToString()
            $video = Join-Path $work "fx_$fmt.mkv"
            Run-Ffmpeg ($sIn + @('-/filter_complex', $graphB, '-map', '[vfx]', '-r', $fps, '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '12', '-pix_fmt', 'yuv420p', $video)) "$id $fmt effects"
        }

        # ---- 3. finish: filter effects, grain, text, fades ------------------------------------------
        $vf = '[0:v]setsar=1'
        $af = '[1:a]anull'
        foreach ($e in $effects) {
            if ($filterTypes -notcontains $e.type -and -not ((P $e 'audio' $false) -and $segTypes -contains $e.type)) { continue }
            $wins = Effect-Windows $e $onsets $total
            if ($wins.Count -eq 0) { continue }
            $en = Enable-Expr $wins
            $seed = [int](P $e 'seed' ((Seed-Of "$id $($e.type) $(P $e 't' 0)") % 1000))
            switch ($e.type) {
                'rgbsplit' { $am = [int](P $e 'amount' 14); $vf += ",rgbashift=rh=${am}:bh=-${am}:rv=$([int]($am/3)):enable='$en'" }
                'tear' {
                    $am = [int](P $e 'amount' 60); $band = [int](P $e 'band' ([int]($H / 24)))
                    $o = "($am*lt(mod(floor(Y/$band)*7+N*13+$seed,11),3)*sin(N*0.7+floor(Y/$band)+$seed))"
                    $vf += ",format=gbrp,geq=r='r(X+$o,Y)':g='g(X+$o,Y)':b='b(X+$o,Y)':enable='$en',format=yuv420p"
                }
                'scanlines' { $op = [double](P $e 'opacity' 0.45); $vf += ",drawgrid=w=iw:h=4:t=1:c=0x$($cardColor)@$(N $op):enable='$en'" }
                'trails' { $vf += ",lagfun=decay=$(N ([double](P $e 'decay' 0.94))):enable='$en'" }
                'flash' {
                    $fc = (Hex-Of (P $e 'color' 'rubric')).TrimStart('#')
                    $vf += ",drawbox=x=0:y=0:w=iw:h=ih:t=fill:color=0x${fc}@$(N ([double](P $e 'opacity' 0.3))):enable='$en'"
                }
            }
            if ((P $e 'audio' $false)) { $af += ",acrusher=bits=$([int](P $e 'bits' 6)):mode=log:aa=0.5:samples=$([int](P $e 'downsample' 4)):enable='$en'" }
        }
        if ($grain -gt 0) { $vf += ",noise=alls=$([int]$grain):allf=t:all_seed=$((Seed-Of $id) % 100000)" }
        $assFile = "text_$fmt.ass"
        Write-Ass (Join-Path $work $assFile) $W $H $caps $(if ($H -gt $W) { P $pl 'subtitle_bottom' $null } else { $null })
        $vf += ",ass=filename=${assFile}:fontsdir=fonts"
        $vf += (",fade=t=in:d={0}:color=0x{3},fade=t=out:st={1}:d={2}:color=0x{3},trim=end={4},format=yuv420p[vout]" -f (N ([Math]::Max($fadeIn, 0.01))), (N ($total - $fadeOut)), (N ([Math]::Max($fadeOut, 0.01))), $cardColor, (N $total))
        $graphC = Join-Path $work "graph_finish_$fmt.txt"
        Write-Utf8 $graphC ($vf + ";`n" + $af + '[aout]')
        $name = "{0}_{1}_{2}{3}.mp4" -f $id, $Lang, $fmt, $(if ($isDraft) { '_draft' } else { '' })
        $dest = Join-Path $final $name
        Push-Location $work
        try {
            Run-Ffmpeg @('-i', $video, '-i', $timeline, '-/filter_complex', $graphC, '-map', '[vout]', '-map', '[aout]',
                '-c:v', 'libx264', '-preset', 'medium', '-crf', '18', '-maxrate', '16M', '-bufsize', '32M', '-pix_fmt', 'yuv420p', '-r', $fps,
                '-c:a', 'aac', '-b:a', '256k', '-ar', '48000', '-movflags', '+faststart', '-t', (N $total), $dest) "$id $fmt finish"
        } finally { Pop-Location }
        # (a finished film replaces its draft; a draft never touches a finished film)
        if (-not $isDraft) {
            $old = Join-Path $final ("{0}_{1}_{2}_draft.mp4" -f $id, $Lang, $fmt)
            if (Test-Path $old) { Remove-Item $old }
        }
        Write-Host ("  {0}: {1:N2} s" -f $name, (Duration $dest))
    }
    Write-Host "  -> $final"
}
