[CmdletBinding()]
param([switch]$RestoreKnown)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$srcDir = Join-Path $root 'project/src'

# Git blob IDs of the reviewed Work Bench V1.2.07 output (SDIO2, divider 4).
# Git normalizes line endings according to .gitattributes before hashing.
$knownGenerated = @{
    'at32_sdio.c' = 'cb3e4a7ee73341279858dfb0f9fa65e7067e3293'
    'sd_diskio.c' = '59a9f95dfa89be1e81d1a6ee86ab28dc17facad3'
}

# Check the integration code that the generator can overwrite, not the marker macros.
$checks = [ordered]@{
    'at32_sdio.c' = [ordered]@{
        'receive flow control enable' = 'sdio_flow_control_enable\s*\(\s*SDIOx\s*,\s*TRUE\s*\)\s*;'
        'bounded receive polling and cleanup' = 'status\s*=\s*sdio_receive_poll\s*\(\s*\(\s*uint8_t\s*\*\s*\)\s*buf\s*,\s*length\s*,\s*SDIO_DTCMPL_FLAG\s*\)\s*;\s*if\s*\(\s*status\s*!=\s*SD_OK\s*\)\s*\{\s*sdio_abort_receive\s*\(\s*\)\s*;'
        'command completion timeout' = 'sdio_wait_command\s*\(\s*SDIO_CMDCMPL_FLAG\s*\)'
        'command response timeout' = 'sdio_wait_command\s*\(\s*SDIO_CMD_RESPONSE_FLAGS\s*\)'
    }
    'sd_diskio.c' = [ordered]@{
        'initialization status capture' = '\binit_status\s*=\s*sd_init\s*\(\s*\)'
        'single-block read status capture' = '\bread_status\s*=\s*sd_block_read\s*\('
        'multi-block read status capture' = '\bread_status\s*=\s*sd_mult_blocks_read\s*\('
    }
}

function Get-MissingChecks([string]$File, [string]$Source) {
    $source = $source -creplace '(?s:/\*.*?\*/)|//[^\r\n]*', ' '
    foreach ($item in $checks[$File].GetEnumerator()) {
        if ($source -cnotmatch $item.Value) {
            "missing $($item.Key)"
        }
    }
}

function Get-WorkingTreeFailures {
    foreach ($file in $checks.Keys) {
        $path = Join-Path $srcDir $file
        $issues = if (Test-Path -LiteralPath $path -PathType Leaf) {
            Get-MissingChecks $file (Get-Content -LiteralPath $path -Raw)
        } else {
            'missing source file'
        }
        foreach ($issue in $issues) {
            [pscustomobject]@{ File = $file; Issue = $issue }
        }
    }
}

function Restore-KnownOutput([string[]]$Files) {
    $git = Get-Command git -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $git) {
        throw 'Git is required to restore the TF/SDIO patches. Add Git to the PATH used by Keil.'
    }
    $revision = & $git.Source -C $root rev-parse --verify HEAD
    if ($LASTEXITCODE -ne 0) {
        throw 'No Git HEAD is available to restore the TF/SDIO patches.'
    }

    $paths = @('project/src/at32_sdio.c', 'project/src/sd_diskio.c')
    & $git.Source -C $root diff --cached --quiet $revision -- @paths
    if ($LASTEXITCODE -ne 0) {
        throw 'Could not verify that both TF/SDIO files match HEAD in the Git index. Review staged changes before restoring.'
    }

    $restorePaths = @()
    foreach ($file in $Files) {
        $relative = "project/src/$file"
        $currentHash = & $git.Source -C $root hash-object "--path=$relative" -- $relative
        if ($LASTEXITCODE -ne 0 -or $currentHash -cne $knownGenerated[$file]) {
            throw "$relative differs from the known Work Bench output. Review the diff; no files were overwritten."
        }
        $committed = & $git.Source -C $root show "${revision}:$relative"
        if ($LASTEXITCODE -ne 0 -or @(Get-MissingChecks $file ($committed -join "`n")).Count -ne 0) {
            throw "$relative does not have a complete TF/SDIO patch in HEAD. No files were overwritten."
        }
        $restorePaths += $relative
    }

    & $git.Source -C $root restore "--source=$revision" --worktree -- @restorePaths
    if ($LASTEXITCODE -ne 0) {
        throw 'Git could not restore the TF/SDIO files.'
    }
    foreach ($relative in $restorePaths) {
        Write-Output "TF patch check: restored $relative from HEAD (known Work Bench output)."
    }
}

$failures = @(Get-WorkingTreeFailures)
if ($RestoreKnown -and $failures.Count -gt 0) {
    try {
        Restore-KnownOutput @($failures.File | Select-Object -Unique)
        $failures = @(Get-WorkingTreeFailures)
    } catch {
        Write-Output "TF patch check: $($_.Exception.Message)"
    }
}

if ($failures.Count -gt 0) {
    foreach ($failure in $failures) {
        Write-Output "TF patch check: $($failure.File): $($failure.Issue)"
    }
    Write-Output 'Review the TF/SDIO diff after code generation (see project/AGENTS.md).'
    exit 2
}

Write-Output 'TF/SDIO patch check passed.'
exit 0
