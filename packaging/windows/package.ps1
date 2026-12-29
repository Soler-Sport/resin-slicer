# Packs build\bin (made by build_msvc.bat; the program alone, without the tests and command-line tools) into
# resin-slicer-<channel>-windows-x64.zip and puts it into the package registry of the project; for the channel
# "nightly" also nightly-windows.json, which the nightly channel of the program reads (app/UpdateCore.h).
# In CI it uploads with the job token; on a PC (the Windows runner is often off) with glab, signed in to the server;
# with -NoUpload (GitHub Actions, which publishes the files itself) it only leaves them in the repository folder:
#   powershell -NoProfile -ExecutionPolicy Bypass -File packaging\windows\package.ps1 -Channel nightly
param([Parameter(Mandatory = $true)][string]$Channel, [switch]$NoUpload)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8  # git writes UTF-8: a Cyrillic commit title would come in garbled
Set-Location (Join-Path $PSScriptRoot '..\..')

$name = "resin-slicer-$Channel-windows-x64"
Remove-Item "pkg\$name", "$name.zip" -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "pkg\$name" | Out-Null
Copy-Item build\bin\* "pkg\$name" -Recurse
Get-ChildItem "pkg\$name" -Recurse -Include *_tests.exe, rs_bench.exe, rs_cli.exe, rs_send.exe | Remove-Item
Compress-Archive -Path "pkg\$name" -DestinationPath "$name.zip" -Force
$files = @("$name.zip")

if ($Channel -eq 'nightly') {
  # the version as packaging/linux/package.sh makes it: the next release, or a tag of it, counts as newer
  $base = (Select-String -Path CMakeLists.txt -Pattern 'project\(resin_slicer VERSION ([0-9.]+)').Matches[0].Groups[1].Value
  $date = git show -s --format=%cI HEAD
  $stamp = ([DateTimeOffset]::Parse($date)).UtcDateTime.ToString('yyyyMMddHHmm')
  $manifest = [ordered]@{
    version = "$base-nightly.$stamp.g$(git rev-parse --short HEAD)"
    commit  = "$(git rev-parse HEAD)"
    date    = "$date"
    title   = "$(git show -s --format=%s HEAD)"
    files   = @("$name.zip")
  }
  [IO.File]::WriteAllText("$PWD\nightly-windows.json", ($manifest | ConvertTo-Json), (New-Object Text.UTF8Encoding($false)))
  $files += 'nightly-windows.json'  # last: the manifest never names a file not there yet
}

if ($NoUpload) {
  $files | ForEach-Object { "made $_" }
  return
}

foreach ($f in $files) {
  if ($env:CI_JOB_TOKEN) {
    Invoke-RestMethod -Method Put -Headers @{ 'JOB-TOKEN' = $env:CI_JOB_TOKEN } -InFile $f -Uri "$($env:PACKAGE_BASE)/$f"
  } else {
    glab api --hostname gitlab.vorten.ru --method PUT "projects/so1er%2Fresin-slicer/packages/generic/resin-slicer/$Channel/$f" --input $f
    if ($LASTEXITCODE) { throw "upload of $f failed" }
  }
  "uploaded $f"
}
