# Puts the compiled paper (PaperDoc/rysum_paper/main.pdf) online as the one asset of the GitHub
# release "paper", replacing the previous one. The PDF is not tracked in git (every build would add
# another 6 MB to the history); this release always holds just the latest build, at
#   https://github.com/Inxoy/rysum/releases/download/paper/rysum_paper.pdf
# Needs the GitHub CLI (gh), signed in.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$pdf = Join-Path $root 'PaperDoc/rysum_paper/main.pdf'
if (-not (Test-Path $pdf)) { throw "no compiled paper at $pdf" }

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) 'rysum_paper.pdf'
Copy-Item $pdf $tmp -Force

gh release view paper *> $null
if ($LASTEXITCODE -ne 0) {
    gh release create paper --title 'Rysum: technical documentation (latest build)' `
        --notes 'The compiled paper, replaced with every update. Sources: PaperDoc/rysum_paper/.' `
        --latest=false
}
gh release upload paper $tmp --clobber
Remove-Item $tmp
Write-Host 'https://github.com/Inxoy/rysum/releases/download/paper/rysum_paper.pdf'
