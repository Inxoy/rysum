<#
.SYNOPSIS
  Finished social-media films from an edit plan (scripts/video/plans/<id>.json): renders the plan's clips
  with RysumVideo (cached, so only changed clips are rendered again), cuts them together, lays the
  voiceover takes into their slots, ducks the organ under the voice, burns in the captions, sets the
  loudness and writes one .mp4 per format. Without voiceover takes it still makes a draft (captions only,
  the voice lines as subtitles), named ..._draft.mp4.

.EXAMPLE
  # what to record for a film (slots, lengths, file names)
  scripts/video/assemble-video.ps1 -Plan 01-zehn-kuehe -Lang de -Sheet

.EXAMPLE
  # the film, vertical only, German voice
  scripts/video/assemble-video.ps1 -Plan 01-zehn-kuehe -Lang de -Formats vertical

.EXAMPLE
  # every plan, all of its formats
  scripts/video/assemble-video.ps1 -All -Lang de

.EXAMPLE
  # test the cutting without the renderer (coloured test pictures and a tone instead of the clips)
  scripts/video/assemble-video.ps1 -Plan 03-ein-akkord-acht-raeume -Placeholder
#>
param(
    [string] $Plan,
    [switch] $All,
    [ValidateSet('de', 'en')] [string] $Lang = 'de',
    [string[]] $Formats,
    [string] $Out,
    [string] $Voice,
    [string] $MidiDir,
    [string] $Samples,
    [string] $Exe,
    [switch] $Placeholder,
    [switch] $NoSubtitles,
    [switch] $Draft,
    [switch] $Sheet,
    [switch] $Force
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
$rendersRoot = Join-Path (Split-Path -Parent $main) 'video-renders'      # beside the repository, never in it
if (-not $Out) { $Out = Join-Path $rendersRoot 'social' }
if (-not $Voice) { $Voice = Join-Path $Out 'voiceover' }
if (-not $MidiDir) { $MidiDir = Join-Path $rendersRoot 'midi' }
$planDir = Join-Path $PSScriptRoot 'plans'
$fontSrc = Join-Path $repo 'plugin\resources\IBMPlexSansCondensed-SemiBold.ttf'

$ffmpeg = (Get-Command ffmpeg -ErrorAction SilentlyContinue)
$ffprobe = (Get-Command ffprobe -ErrorAction SilentlyContinue)
if (-not $Sheet -and (-not $ffmpeg -or -not $ffprobe)) {
    throw 'ffmpeg / ffprobe are not on the PATH (winget install Gyan.FFmpeg, then open a new terminal).'
}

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
$formatSize = @{ vertical = @(1080, 1920); square = @(1080, 1080); landscape = @(1920, 1080) }
if ($Formats) {
    # (-Formats vertical,square from cmd or -File arrives as one string)
    $Formats = @($Formats | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    foreach ($f in $Formats) { if (-not $formatSize.ContainsKey($f)) { throw "unknown format '$f' (vertical, square, landscape)" } }
}

# wraps a caption into lines that fit the frame (the plan's own line breaks are kept)
function Wrap([string] $text, [int] $maxChars) {
    $lines = New-Object Collections.Generic.List[string]
    foreach ($para in ($text -split "`n")) {
        $line = ''
        foreach ($w in ($para -split ' ')) {
            if ($line.Length -eq 0) { $line = $w }
            elseif (($line.Length + 1 + $w.Length) -le $maxChars) { $line = "$line $w" }
            else { $lines.Add($line); $line = $w }
        }
        $lines.Add($line)
    }
    return ($lines -join "`n")
}

# ---------------------------------------------------------------------------------------------------------
# the plans to make
$plans = @()
if ($All) { $plans = Get-ChildItem $planDir -Filter '*.json' | Sort-Object Name | ForEach-Object { $_.FullName } }
elseif ($Plan) {
    if (Test-Path $Plan) { $plans = @((Resolve-Path $Plan).Path) }
    else {
        $hit = Get-ChildItem $planDir -Filter '*.json' | Where-Object { $_.BaseName -like "$Plan*" } | Select-Object -First 1
        if (-not $hit) { throw "no plan '$Plan' in $planDir" }
        $plans = @($hit.FullName)
    }
} else { throw 'give -Plan <id or file> or -All' }

# ---------------------------------------------------------------------------------------------------------
# one clip, rendered (or taken from the cache): returns @{ video = @{fmt = file}; wav = file }
function Get-Clip($clip, [string[]] $fmts, $pl) {
    $fps = [int](P $pl 'fps' 30)
    $seconds = [double](P $clip 'seconds' 10)
    $midi = P $clip 'midi'
    $bes = P $clip 'besetzung'
    # generated MIDI starts after a second of silence: the film's light settles in it (the shots' in/out
    # points stay counted from the first note; a MIDI file is taken as it is)
    $pre = if ($midi -and -not ($midi -is [string])) { [double](P $clip 'preroll' 1.0) } else { 0.0 }
    $len = $seconds + $pre
    $desc = [ordered]@{
        midi = if ($midi -is [string]) { $midi } elseif ($midi) { ($midi | ConvertTo-Json -Depth 20 -Compress) } else { '' }
        bes = if ($bes -is [string]) { $bes } elseif ($bes) { ($bes | ConvertTo-Json -Depth 20 -Compress) } else { '' }
        patch = P $clip 'patch' ''; room = P $clip 'room' ''; camera = P $clip 'camera' 'orbit'; view = P $clip 'view' 'saal'
        seconds = $seconds; start = P $clip 'start' 0; tail = P $clip 'tail' 4; tempo = P $clip 'tempo' 0
        output = P $clip 'output' 'binaural'; ears = P $clip 'ears' 'camera'; fps = $fps; ph = [bool]$Placeholder; pre = $pre
    }
    if ($midi -is [string] -and $midi) {
        $mf = if ([IO.Path]::IsPathRooted($midi)) { $midi } else { Join-Path $MidiDir $midi }
        if (-not (Test-Path $mf)) { throw "clip $($clip.id): MIDI file not found: $mf" }
        $desc.midiStamp = (Get-Item $mf).LastWriteTimeUtc.Ticks
    }
    $key = Hash (($desc | ConvertTo-Json -Compress))
    $dir = Join-Path $Out "clips\$key"
    New-Item -ItemType Directory -Force $dir | Out-Null
    $wav = Join-Path $dir 'clip.wav'
    $missing = @($fmts | Where-Object { $Force -or -not (Test-Path (Join-Path $dir "clip_$_.video.mp4")) })
    if ($missing.Count -gt 0 -or -not (Test-Path $wav)) {
        if ($missing.Count -eq 0) { $missing = @($fmts[0]) }
        if ($Placeholder) {
            Write-Host ("  clip {0}: placeholder, {1} s" -f $clip.id, $len)
            $label = Join-Path $dir 'label.txt'
            [IO.File]::WriteAllText($label, ("PLATZHALTER  " + $clip.id + "`n" + (P $clip 'room' '') + "  " + (P $clip 'camera' '') + "  " + (P $clip 'view' 'saal')), $utf8)
            Copy-Item $fontSrc (Join-Path $dir 'font.ttf') -Force
            Push-Location $dir
            try {
                $hue = [Convert]::ToInt32((Hash $clip.id).Substring(0, 2), 16) * 360 / 255
                foreach ($f in $missing) {
                    $w, $h = $formatSize[$f]
                    Run-Ffmpeg @('-f', 'lavfi', '-i', "testsrc2=s=${w}x${h}:r=${fps}:d=$(N $len)",
                        '-vf', "hue=h=$(N $hue):s=0.6,drawtext=fontfile=font.ttf:textfile=label.txt:fontsize=$([int]($w/18)):fontcolor=white:box=1:boxcolor=black@0.6:boxborderw=20:x=(w-text_w)/2:y=(h-text_h)/2",
                        '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '23', '-pix_fmt', 'yuv420p', "clip_$f.video.mp4") "placeholder $($clip.id)"
                }
                Run-Ffmpeg @('-f', 'lavfi', '-i', "sine=f=220:d=$(N $len):r=48000", '-af', 'volume=-18dB,aformat=channel_layouts=stereo', '-ar', '48000', 'clip.wav') "placeholder sound $($clip.id)"
            } finally { Pop-Location }
        } else {
            if (-not (Test-Path $Exe)) { throw "RysumVideo.exe not found at $Exe - build it (cmake --build plugin/build-dev2 --config Release --target RysumVideo) or use -Placeholder" }
            $a = @('--samples', $Samples, '--out', $dir, '--name', 'clip', '--formats', ($missing -join ','), '--fps', $fps,
                   '--camera', $desc.camera, '--view', $desc.view, '--seconds', (N $len), '--tail', (N ([double]$desc.tail)),
                   '--output', $desc.output, '--ears', $desc.ears, '--ffmpeg', $ffmpeg.Source, '--crf', '16')
            if ($midi -is [string] -and $midi) {
                $a += @('--midi', $(if ([IO.Path]::IsPathRooted($midi)) { $midi } else { Join-Path $MidiDir $midi }))
            } elseif ($midi) {
                $spec = Join-Path $dir 'midi.json'
                $m = ($midi | ConvertTo-Json -Depth 20) | ConvertFrom-Json
                # (--tempo stretches the silence too: written shorter, it lasts $pre seconds)
                $tf = if ([double]$desc.tempo -gt 0) { [double]$desc.tempo } else { 1.0 }
                $m | Add-Member -NotePropertyName preroll -NotePropertyValue ($pre * $tf) -Force
                [IO.File]::WriteAllText($spec, ($m | ConvertTo-Json -Depth 20), $utf8)
                $py = Get-Command py -ErrorAction SilentlyContinue
                if (-not $py) { $py = Get-Command python -ErrorAction Stop }
                & $py.Source (Join-Path $PSScriptRoot 'make_clip_midi.py') $spec (Join-Path $dir 'clip.mid') | Out-Null
                if ($LASTEXITCODE -ne 0) { throw "clip $($clip.id): MIDI could not be written" }
                $a += @('--midi', (Join-Path $dir 'clip.mid'))
            }
            if ($bes -is [string] -and $bes) { $a += @('--besetzung', (Join-Path $repo $bes)) }
            elseif ($bes) {
                $bf = Join-Path $dir 'besetzung.json'
                [IO.File]::WriteAllText($bf, ($bes | ConvertTo-Json -Depth 20), $utf8)
                $a += @('--besetzung', $bf)
            }
            if ($desc.patch) { $a += @('--patch', $desc.patch) }
            if ($desc.room) { $a += @('--room', $desc.room) }
            if ([double]$desc.start -gt 0) { $a += @('--start', (N ([double]$desc.start))) }
            if ([double]$desc.tempo -gt 0) { $a += @('--tempo', (N ([double]$desc.tempo))) }
            Write-Host ("  clip {0}: rendering {1} s ({2}) ..." -f $clip.id, $len, ($missing -join ', '))
            $log = & $Exe @a 2>&1
            if ($LASTEXITCODE -ne 0) { $log | Write-Host; throw "RysumVideo failed on clip $($clip.id)" }
            [IO.File]::WriteAllLines((Join-Path $dir 'render.log'), [string[]]$log, $utf8)
            $log | Where-Object { $_ -match '^(patch|room|stage|took|  voice)' } | ForEach-Object { Write-Host "    $_" }
        }
    } else {
        Write-Host ("  clip {0}: from the cache" -f $clip.id)
    }
    $v = @{}
    foreach ($f in $fmts) { $v[$f] = Join-Path $dir "clip_$f.video.mp4" }
    return @{ video = $v; wav = $wav; seconds = $seconds; offset = $pre }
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
        $len = [double]$shots[$i].out - [double]$shots[$i].in
        $tr = [string](P $shots[$i] 'transition' 'cut')
        $td = if ($i -gt 0 -and $tr -ne 'cut') { [double](P $shots[$i] 'tdur' 0.5) } else { 0.0 }
        $t -= $td
        $starts += $t
        $t += $len
    }
    $total = $t

    # the recording sheet
    if ($Sheet) {
        Write-Host ("{0}  ({1:N1} s, voice: {2})" -f $id, $total, $Lang)
        foreach ($s in $slots) {
            $f = Join-Path $vodir ("{0}_{1}.wav" -f $Lang, $s.slot)
            $state = if (Test-Path $f) { 'recorded' } else { 'missing' }
            Write-Host ("  {0}  at {1,5:N1} s  max {2,4:N1} s  {3,-8} {4}" -f $s.slot, [double]$s.t, [double]$s.max, $state, $f)
            Write-Host ("      ""{0}""" -f (Text-Of $s.text))
        }
        continue
    }

    Write-Host ("== {0}: {1:N1} s, {2}, voice {3}" -f $id, $total, ($fmts -join ', '), $Lang)
    $clips = @{}
    foreach ($c in $pl.clips) { $clips[$c.id] = Get-Clip $c $fmts $pl }
    foreach ($s in $shots) {
        $c = $clips[$s.clip]
        if (-not $c) { throw "shot uses unknown clip '$($s.clip)'" }
        if ([double]$s.out -gt $c.seconds + 0.01) { throw "shot of clip $($s.clip) ends at $($s.out) s, the clip is $($c.seconds) s" }
    }

    # the voiceover takes that exist
    $takes = @()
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
            $takes += @{ slot = $s; file = $f; dur = $d }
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

    $work = Join-Path $Out "work\$id"
    New-Item -ItemType Directory -Force $work | Out-Null
    Copy-Item $fontSrc (Join-Path $work 'font.ttf') -Force
    $final = Join-Path $Out $id
    New-Item -ItemType Directory -Force $final | Out-Null

    # subtitles for the platforms' own caption tracks (the voice lines at their slots)
    $srt = New-Object Text.StringBuilder
    $k = 1
    foreach ($s in $slots) {
        $a = [double]$s.t; $b = $a + [double]$s.max
        $fmtT = { param($x) $ts = [TimeSpan]::FromSeconds($x); '{0:00}:{1:00}:{2:00},{3:000}' -f [int][Math]::Floor($ts.TotalHours), $ts.Minutes, $ts.Seconds, $ts.Milliseconds }
        [void]$srt.AppendLine($k); [void]$srt.AppendLine(("{0} --> {1}" -f (& $fmtT $a), (& $fmtT $b))); [void]$srt.AppendLine((Text-Of $s.text)); [void]$srt.AppendLine('')
        $k++
    }
    if ($slots.Count -gt 0) { [IO.File]::WriteAllText((Join-Path $final "${id}_$Lang.srt"), $srt.ToString(), $utf8) }

    foreach ($fmt in $fmts) {
        $W, $H = $formatSize[$fmt]
        $inputs = @()
        $g = New-Object Text.StringBuilder
        # the shots
        for ($i = 0; $i -lt $shots.Count; $i++) {
            $s = $shots[$i]; $c = $clips[$s.clip]
            $inputs += @('-i', $c.video[$fmt], '-i', $c.wav)
            $vi = 2 * $i; $ai = 2 * $i + 1
            $gain = [double](P $s 'organ_db' 0)
            [void]$g.AppendLine(("[{0}:v]trim=start={1}:end={2},setpts=PTS-STARTPTS,fps={3},scale={4}:{5},setsar=1,format=yuv420p,settb=AVTB[v{6}];" -f $vi, (N ([double]$s.in + $c.offset)), (N ([double]$s.out + $c.offset)), $fps, $W, $H, $i))
            $len = [double]$s.out - [double]$s.in
            [void]$g.AppendLine(("[{0}:a]atrim=start={1}:end={2},asetpts=PTS-STARTPTS,aresample=48000,aformat=sample_fmts=fltp:channel_layouts=stereo,volume={3}dB,afade=t=in:d=0.01,afade=t=out:st={4}:d=0.01[a{5}];" -f $ai, (N ([double]$s.in + $c.offset)), (N ([double]$s.out + $c.offset)), (N $gain), (N ($len - 0.01)), $i))
        }
        # joined: a cut is a concat, anything else an xfade of that name ("dissolve" = fade)
        $accLen = [double]$shots[0].out - [double]$shots[0].in
        $vacc = 'v0'; $aacc = 'a0'
        for ($i = 1; $i -lt $shots.Count; $i++) {
            $tr = [string](P $shots[$i] 'transition' 'cut')
            $len = [double]$shots[$i].out - [double]$shots[$i].in
            if ($tr -eq 'cut') {
                [void]$g.AppendLine(("[{0}][v{1}]concat=n=2:v=1:a=0[vj{1}];[{2}][a{1}]concat=n=2:v=0:a=1[aj{1}];" -f $vacc, $i, $aacc))
                $accLen += $len
            } else {
                $td = [double](P $shots[$i] 'tdur' 0.5)
                $xf = switch ($tr) { 'dissolve' { 'fade' } 'black' { 'fadeblack' } 'white' { 'fadewhite' } default { $tr } }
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
        # the voice
        $mixIn = '[organ]'; $n = 1
        $base = 2 * $shots.Count
        for ($j = 0; $j -lt $takes.Count; $j++) {
            $tk = $takes[$j]
            $inputs += @('-i', $tk.file)
            $ms = [int]([double]$tk.slot.t * 1000)
            [void]$g.AppendLine(("[{0}:a]aresample=48000,aformat=sample_fmts=fltp:channel_layouts=stereo,highpass=f=80,acompressor=threshold=-20dB:ratio=3:attack=5:release=120,volume={1}dB,adelay={2}|{2}[vo{3}];" -f ($base + $j), (N $voDb), $ms, $j))
            $mixIn += "[vo$j]"; $n++
        }
        if ($n -gt 1) { [void]$g.AppendLine(("{0}amix=inputs={1}:normalize=0:duration=first[mix];" -f $mixIn, $n)) }
        else { [void]$g.AppendLine('[organ]anull[mix];') }
        [void]$g.AppendLine(("[mix]loudnorm=I={0}:TP=-1.5:LRA=11,aresample=48000,afade=t=in:d={1},afade=t=out:st={2}:d={3},atrim=end={4}[aout];" -f (N $lufs), (N ([Math]::Max($fadeIn, 0.01))), (N ($total - $fadeOut)), (N ([Math]::Max($fadeOut, 0.01))), (N $total)))

        # captions (and, in a draft, the voice lines as subtitles)
        $caps = @()
        foreach ($c in @(P $pl 'captions' @())) { $caps += @{ t = [double]$c.t; d = [double]$c.d; text = (Text-Of $c.text); pos = (P $c 'pos' 'upper'); style = (P $c 'style' 'line') } }
        $subsOn = -not $NoSubtitles -and ($isDraft -or [bool](P $pl 'subtitles' $true))
        if ($subsOn) { foreach ($s in $slots) { $caps += @{ t = [double]$s.t; d = [double]$s.max; text = (Text-Of $s.text); pos = 'sub'; style = 'sub' } } }
        $short = [Math]::Min($W, $H)
        $subBottom = if ($H -gt $W) { P $pl 'subtitle_bottom' $null } else { $null }   # (tall frames: above a page in split views)
        $vf = "[$vacc]"
        $ci = 0
        foreach ($c in $caps) {
            if (-not $c.text) { continue }
            $size = switch ($c.style) { 'title' { [int]($short * 0.085) } 'small' { [int]($short * 0.036) } 'sub' { [int]($short * 0.05) } default { [int]($short * 0.056) } }
            $maxChars = [int](($W - 2 * 0.08 * $W) / ($size * 0.47))
            $txt = Wrap $c.text $maxChars
            $tf = "cap_${fmt}_$ci.txt"
            [IO.File]::WriteAllText((Join-Path $work $tf), $txt, $utf8)
            $tall = $H -gt $W
            $y = switch ($c.pos) {
                'top' { if ($tall) { 'h*0.10' } else { 'h*0.08' } }
                'center' { '(h-text_h)/2' }
                'lower' { if ($tall) { 'h*0.66-text_h' } else { 'h*0.84-text_h' } }
                'sub' { if ($subBottom) { "h*$(N $subBottom)-text_h" } elseif ($tall) { 'h*0.73-text_h' } else { 'h*0.92-text_h' } }
                default { if ($tall) { 'h*0.22' } else { 'h*0.12' } }   # upper
            }
            $a = $c.t; $b = $c.t + $c.d; $f = 0.25
            $alpha = "if(lt(t,{0}),0,if(lt(t,{1}),(t-{0})/{4},if(lt(t,{2}),1,if(lt(t,{3}),({3}-t)/{4},0))))" -f (N $a), (N ($a + $f)), (N ($b - $f)), (N $b), (N $f)
            $boxA = if ($c.style -eq 'title') { '0.0' } else { '0.55' }
            $vf += ("drawtext=fontfile=font.ttf:textfile={0}:expansion=none:fontsize={1}:fontcolor=white:line_spacing={2}:text_align=C:box=1:boxcolor=black@{3}:boxborderw={4}:shadowcolor=black@0.7:shadowx=2:shadowy=2:x=(w-text_w)/2:y={5}:enable='between(t,{6},{7})':alpha='{8}'," -f $tf, $size, [int]($size * 0.25), $boxA, [int]($size * 0.35), $y, (N $a), (N $b), $alpha)
            $ci++
        }
        $vf += ("fade=t=in:d={0},fade=t=out:st={1}:d={2},trim=end={3}[vout]" -f (N ([Math]::Max($fadeIn, 0.01))), (N ($total - $fadeOut)), (N ([Math]::Max($fadeOut, 0.01))), (N $total))
        [void]$g.AppendLine($vf)

        $script = Join-Path $work "graph_$fmt.txt"
        [IO.File]::WriteAllText($script, $g.ToString(), $utf8)
        $name = "{0}_{1}_{2}{3}.mp4" -f $id, $Lang, $fmt, $(if ($isDraft) { '_draft' } else { '' })
        $dest = Join-Path $final $name
        Push-Location $work
        try {
            Run-Ffmpeg ($inputs + @('-/filter_complex', $script, '-map', '[vout]', '-map', '[aout]',
                '-c:v', 'libx264', '-preset', 'medium', '-crf', '18', '-maxrate', '16M', '-bufsize', '32M', '-pix_fmt', 'yuv420p', '-r', $fps,
                '-c:a', 'aac', '-b:a', '256k', '-ar', '48000', '-movflags', '+faststart', '-t', (N $total), $dest)) "$id $fmt"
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
