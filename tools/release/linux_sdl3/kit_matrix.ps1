<#
.SYNOPSIS
  Smoke-test a ROM-free Linux kit archive on clean distribution images (Docker).
.EXAMPLE
  pwsh tools/release/linux_sdl3/kit_matrix.ps1 -Package D:\out\SmashTV-1.0.18-Linux-x64.tar.gz -Rom rom\smashtv.zip
#>
param(
    [Parameter(Mandatory)] [string] $Package,
    [Parameter(Mandatory)] [string] $Rom,
    [string[]] $Only,
    [int] $Jobs = 6,
    [int] $Parallel = 2,
    [string] $LogDirectory = (Join-Path ([IO.Path]::GetTempPath()) 'stv-kit-matrix')
)
$ErrorActionPreference = 'Stop'
# image => (install command, expected SDL3 source). Only a compiler and Python:
# no SDL3 package, except musl Alpine where the system SDL3 is the fallback.
$matrix = [ordered]@{
    'ubuntu:20.04'        = @('apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq g++ g++-10 python3 >/dev/null', 'bundled')
    'ubuntu:22.04'        = @('apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq g++ python3 >/dev/null', 'bundled')
    'ubuntu:24.04'        = @('apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq g++ python3 xvfb xauth >/dev/null', 'bundled')
    'debian:12'           = @('apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq g++ python3 >/dev/null', 'bundled')
    # Opt-in route: a distribution SDL3 selected with STV_SDL=system.
    'debian:13'           = @('apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq g++ python3 libsdl3-dev pkg-config >/dev/null && export STV_SDL=system', 'system')
    'fedora:41'           = @('dnf install -y -q gcc-c++ python3 findutils >/dev/null', 'bundled')
    'rockylinux:9'        = @('dnf install -y -q gcc-c++ python3 findutils >/dev/null', 'bundled')
    'archlinux:latest'    = @('pacman -Sy --noconfirm --needed gcc python >/dev/null', 'bundled')
    'opensuse/tumbleweed' = @('zypper -n -q in gcc-c++ python3 tar gzip >/dev/null', 'bundled')
    'alpine:latest'       = @('apk add -q build-base python3 sdl3-dev pkgconf', 'system')
}
$pkg = (Resolve-Path $Package).Path
$rom = (Resolve-Path $Rom).Path
$smoke = (Resolve-Path (Join-Path $PSScriptRoot 'kit_smoke.sh')).Path
New-Item -ItemType Directory -Force $LogDirectory | Out-Null
$images = if ($Only) { $Only -split ',' | Where-Object { $_ } } else { $matrix.Keys }
$unknown = @($images | Where-Object { -not $matrix.Contains($_) })
if ($unknown) { throw "Unknown image(s): $($unknown -join ', '). Known: $($matrix.Keys -join ', ')" }
$running = @()
$results = [ordered]@{}
foreach ($image in $images) {
    while (@($running | Where-Object { $_.State -eq 'Running' }).Count -ge $Parallel) { Start-Sleep 5 }
    $install, $expect = $matrix[$image]
    $log = Join-Path $LogDirectory (($image -replace '[:/]', '_') + '.log')
    $running += Start-Job -Name $image -ScriptBlock {
        param($image, $install, $expect, $pkg, $rom, $smoke, $jobs, $log)
        $cmd = "$install && STV_JOBS=$jobs sh /smoke/kit_smoke.sh $expect"
        docker run --rm -v "$(Split-Path $pkg):/pkg:ro" -v "$(Split-Path $rom):/rom:ro" `
            -v "$(Split-Path $smoke):/smoke:ro" $image sh -c $cmd *> $log
        $LASTEXITCODE
    } -ArgumentList $image, $install, $expect, $pkg, $rom, $smoke, $Jobs, $log
}
$running | Wait-Job | Out-Null
foreach ($job in $running) {
    $code = Receive-Job $job
    $log = Join-Path $LogDirectory (($job.Name -replace '[:/]', '_') + '.log')
    $results[$job.Name] = if ($code -eq 0) { 'PASS' } else { "FAIL ($code)" }
    "{0,-22} {1}  {2}" -f $job.Name, $results[$job.Name], $log
    Get-Content $log | Select-String 'Compilers:|ldd:|Python|system SDL3|frames:|X11 backend|FAIL' | ForEach-Object { "    $($_.Line.Trim())" }
}
if ($results.Values -match 'FAIL') { exit 1 }
