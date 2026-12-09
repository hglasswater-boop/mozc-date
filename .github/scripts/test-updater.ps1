# Exercise the shipped Windows PowerShell updater with a fake GitHub API and
# installer. No network access or installation is performed by these tests.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$updaterPath = (Resolve-Path (Join-Path $PSScriptRoot '../../src/gui/about_dialog/update-mozc-date.ps1')).Path
$testRoot = Join-Path ([IO.Path]::GetTempPath()) ('mozc-date-updater-tests-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $testRoot
$wrapperPath = Join-Path $testRoot 'run-updater.ps1'
$wrapper = @'
param([string]$FixturePath, [string]$UpdaterPath)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$global:UpdaterFixture = Get-Content -LiteralPath $FixturePath -Raw | ConvertFrom-Json
$env:LOCALAPPDATA = $global:UpdaterFixture.stateDirectory
$global:LASTEXITCODE = 0
function Invoke-RestMethod {
  param($Uri, $Headers)
  if ($global:UpdaterFixture.noProxy) { throw 'Direct mode used the system REST client' }
  New-FixtureRelease
}
function New-FixtureRelease {
  $assets = @()
  foreach ($name in $global:UpdaterFixture.assets) {
    $assets += [pscustomobject]@{ name = $name; browser_download_url = "fixture:$name" }
  }
  return [pscustomobject]@{
    tag_name = $global:UpdaterFixture.tag
    assets = $assets
  }
}
function Invoke-WebRequest {
  param([switch]$UseBasicParsing, [string]$Uri, $Headers, [string]$OutFile)
  if ($global:UpdaterFixture.noProxy) { throw 'Direct mode used the system download client' }
  Write-FixtureDownload $Uri $OutFile
}
function Write-FixtureDownload([string]$Uri, [string]$OutFile) {
  $name = Split-Path -Leaf $OutFile
  if ($Uri -cne "fixture:$name" -or $name -cnotin $global:UpdaterFixture.assets) {
    throw "Unexpected network request: $Uri"
  }
  Add-Content -LiteralPath $global:UpdaterFixture.downloads -Value $name -Encoding ASCII
  if ($name.EndsWith('.msi', [StringComparison]::Ordinal)) {
    Copy-Item -LiteralPath $global:UpdaterFixture.payload -Destination $OutFile
  }
  elseif ($name.EndsWith('.msi.sha256', [StringComparison]::Ordinal)) {
    $hash = (Get-FileHash -LiteralPath $global:UpdaterFixture.payload -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($global:UpdaterFixture.corruptHash) { $hash = '0' * 64 }
    Set-Content -LiteralPath $OutFile -Value "$hash  $name" -Encoding ASCII
  }
  else { throw "Unexpected asset: $name" }
}
function Get-Command {
  param($Name, $CommandType, $ErrorAction)
  if (-not $global:UpdaterFixture.noProxy -or
      $Name -ne (Join-Path $env:WINDIR 'System32\curl.exe') -or
      $CommandType -ne 'Application') {
    throw "Unexpected command lookup: $Name"
  }
  return [pscustomobject]@{ Path = 'Invoke-FixtureCurl' }
}
function Invoke-FixtureCurl {
  $options = @($args)
  if ($options.Count -lt 8 -or
      ($options[0..6] -join ' ') -ne '--disable --noproxy * --proto =https --proto-redir =https') {
    throw 'Direct request did not disable proxy and require HTTPS'
  }
  $outIndex = [Array]::IndexOf($options, '--output')
  if ($outIndex -lt 0 -or $options[-2] -ne '--') { throw 'Malformed direct request' }
  $uri = $options[-1]
  $outputPath = $options[$outIndex + 1]
  Add-Content -LiteralPath $global:UpdaterFixture.directRequests -Encoding ASCII -Value $uri
  if ($uri -eq 'https://api.github.com/repos/hglasswater-boop/mozc-date/releases/latest') {
    New-FixtureRelease | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $outputPath -Encoding UTF8
  } else {
    Write-FixtureDownload $uri $outputPath
  }
  $global:LASTEXITCODE = 0
}
function Start-Process {
  param([string]$FilePath, [string[]]$ArgumentList, [string]$Verb,
        [switch]$Wait, [switch]$PassThru)
  if ($FilePath -ne 'msiexec.exe' -or $Verb -ne 'RunAs' -or -not $Wait -or -not $PassThru) {
    throw 'Unexpected installer invocation'
  }
  ConvertTo-Json -InputObject @($ArgumentList) -Compress |
      Set-Content -LiteralPath $global:UpdaterFixture.invocation -Encoding ASCII
  return [pscustomobject]@{ ExitCode = 0 }
}
$parameters = @{}
if ($global:UpdaterFixture.check) { $parameters.Check = $true }
if ($global:UpdaterFixture.noProxy) { $parameters.NoProxy = $true }
if ($global:UpdaterFixture.currentVersion) { $parameters.CurrentVersion = $global:UpdaterFixture.currentVersion }
& $UpdaterPath @parameters
exit $LASTEXITCODE
'@
Set-Content -LiteralPath $wrapperPath -Value $wrapper -Encoding UTF8

function Assert-Equal($Actual, $Expected, [string]$Message) {
  if ($Actual -ne $Expected) { throw "$Message`: expected '$Expected', got '$Actual'" }
}

function Invoke-UpdaterCase(
    [string]$Name, [string]$Tag, [string]$Current = '', [bool]$Check = $false,
    [string[]]$Assets = @('Mozc64_x64.msi', 'Mozc64_x64.msi.sha256'),
    [bool]$CorruptHash = $false, [bool]$NoProxy = $false) {
  $caseDirectory = Join-Path $testRoot $Name
  $null = New-Item -ItemType Directory -Path $caseDirectory
  $payload = Join-Path $caseDirectory 'fake.msi'
  Set-Content -LiteralPath $payload -Value 'Test fixture only' -Encoding ASCII
  $fixturePath = Join-Path $caseDirectory 'fixture.json'
  $fixture = @{
    tag = $Tag
    currentVersion = $Current
    check = $Check
    stateDirectory = Join-Path $caseDirectory 'state'
    payload = $payload
    assets = $Assets
    corruptHash = $CorruptHash
    noProxy = $NoProxy
    directRequests = Join-Path $caseDirectory 'direct-requests.txt'
    downloads = Join-Path $caseDirectory 'downloads.txt'
    invocation = Join-Path $caseDirectory 'installer-arguments.json'
  }
  $fixture | ConvertTo-Json | Set-Content -LiteralPath $fixturePath -Encoding UTF8
  # About launches stock Windows PowerShell 5.1, so test that runtime even when
  # this test harness itself is run by GitHub Actions' pwsh.
  $output = & powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $wrapperPath -FixturePath $fixturePath -UpdaterPath $updaterPath 2>&1
  $code = $LASTEXITCODE
  return [pscustomobject]@{
    Code = $code
    Output = ($output | Out-String).Trim()
    InvokedInstaller = Test-Path -LiteralPath $fixture.invocation
    Fixture = $fixture
  }
}

try {
  foreach ($case in @(
      @{ Name = 'check-product'; Tag = 'v0.2.1'; Display = '0.2.1'; Msi = '100.2.1' },
      @{ Name = 'check-legacy'; Tag = 'v4.0.0.0'; Display = '4.0.0.0'; Msi = '4.0.0' },
      @{ Name = 'check-legacy-mozc'; Tag = 'v3.34.6239.104'; Display = '3.34.6239.104'; Msi = '3.34.6239' },
      @{ Name = 'check-future-major'; Tag = 'v1.0.0'; Display = '1.0.0'; Msi = '101.0.0' }
      @{ Name = 'check-four-component'; Tag = 'v1.0.0.0'; Display = '1.0.0.0'; Msi = '101.0.0' },
      @{ Name = 'check-four-component-max'; Tag = 'v155.255.65535.0'; Display = '155.255.65535.0'; Msi = '255.255.65535' }
  )) {
    $result = Invoke-UpdaterCase -Name $case.Name -Tag $case.Tag -Check $true
    Assert-Equal $result.Code 0 $case.Name
    $info = $result.Output | ConvertFrom-Json
    Assert-Equal $info.product_version $case.Display "$($case.Name) display"
    Assert-Equal $info.msi_version $case.Msi "$($case.Name) MSI"
    Assert-Equal $result.InvokedInstaller $false "$($case.Name) read-only"
  }

  foreach ($case in @(
      @{ Name = 'migrate-v4'; Tag = 'v0.2.1'; Current = '4.0.0.0'; Install = $true },
      @{ Name = 'migrate-v3'; Tag = 'v0.2.1'; Current = '3.34.6239.104'; Install = $true },
      @{ Name = 'upgrade'; Tag = 'v0.2.2'; Current = '0.2.1'; Install = $true },
      @{ Name = 'equal'; Tag = 'v0.2.1'; Current = '0.2.1'; Install = $false },
      @{ Name = 'older'; Tag = 'v0.2.0'; Current = '0.2.1'; Install = $false },
      @{ Name = 'prevent-legacy-downgrade'; Tag = 'v4.0.0.0'; Current = '0.2.1'; Install = $false }
      @{ Name = 'migrate-v4-four'; Tag = 'v1.0.0.0'; Current = '4.0.0.0'; Install = $true },
      @{ Name = 'migrate-v3-four'; Tag = 'v1.0.0.0'; Current = '3.34.6239.104'; Install = $true },
      @{ Name = 'upgrade-four'; Tag = 'v1.0.1.0'; Current = '1.0.0.0'; Install = $true },
      @{ Name = 'equal-four'; Tag = 'v1.0.0.0'; Current = '1.0.0.0'; Install = $false }
  )) {
    $result = Invoke-UpdaterCase -Name $case.Name -Tag $case.Tag -Current $case.Current
    Assert-Equal $result.Code 0 "$($case.Name): $($result.Output)"
    Assert-Equal $result.InvokedInstaller $case.Install "$($case.Name) install decision"
    if ($case.Install) {
      $arguments = Get-Content -LiteralPath $result.Fixture.invocation -Raw | ConvertFrom-Json
      Assert-Equal ($arguments -contains 'REINSTALL=ALL') $false "$($case.Name) major upgrade"
      $statePath = Join-Path $result.Fixture.stateDirectory 'MozcDateEnglish/last-installed-release.txt'
      Assert-Equal (Get-Content -LiteralPath $statePath -Raw).Trim() $case.Tag "$($case.Name) saved tag"
    }
  }

  foreach ($tag in @('0.2.1', 'v0.2', 'v0.2.1-beta', 'v00.2.1', 'v156.0.0', 'v0.256.0', 'v0.0.65536', 'v156.0.0.0', 'v1.0.0.1', 'V0.2.1', "v0.2.1`n")) {
    $result = Invoke-UpdaterCase -Name ('invalid-' + [Guid]::NewGuid().ToString('N')) -Tag $tag -Check $true
    if ($result.Code -eq 0) { throw "Invalid tag was accepted: $tag" }
    Assert-Equal $result.InvokedInstaller $false "Invalid tag $tag"
  }
  $legacy = @('Mozc64_x64.msi', 'Mozc64_x64.msi.sha256')
  $versioned = @('Mozc64_x64-v1.0.5.0.msi', 'Mozc64_x64-v1.0.5.0.msi.sha256')
  foreach ($case in @(
      @{ Name = 'versioned-only'; Assets = $versioned; Expected = $versioned },
      @{ Name = 'prefer-versioned'; Assets = ($versioned + $legacy); Expected = $versioned },
      @{ Name = 'legacy-only'; Assets = ($legacy + 'Mozc64_x64-v1.0.6.0.msi'); Expected = $legacy }
  )) {
    $result = Invoke-UpdaterCase -Name $case.Name -Tag 'v1.0.5.0' -Current '1.0.4.0' -Assets $case.Assets
    Assert-Equal $result.Code 0 "$($case.Name): $($result.Output)"
    Assert-Equal $result.InvokedInstaller $true $case.Name
    $downloaded = @(Get-Content -LiteralPath $result.Fixture.downloads)
    Assert-Equal ($downloaded -join ',') ($case.Expected -join ',') "$($case.Name) matching pair"
    $args = Get-Content -LiteralPath $result.Fixture.invocation -Raw | ConvertFrom-Json
    Assert-Equal ([IO.Path]::GetFileName($args[1].Trim('"'))) $case.Expected[0] "$($case.Name) install filename"
  }

  foreach ($case in @(
      @{ Name = 'missing-versioned-checksum'; Assets = ($legacy + $versioned[0]); Corrupt = $false },
      @{ Name = 'missing-versioned-msi'; Assets = ($legacy + $versioned[1]); Corrupt = $false },
      @{ Name = 'versioned-checksum-mismatch'; Assets = ($versioned + $legacy); Corrupt = $true }
  )) {
    $result = Invoke-UpdaterCase -Name $case.Name -Tag 'v1.0.5.0' -Current '1.0.4.0' -Assets $case.Assets -CorruptHash $case.Corrupt
    if ($result.Code -eq 0) { throw "$($case.Name) update did not fail" }
    Assert-Equal $result.InvokedInstaller $false "$($case.Name) must not invoke installer"
  }
  $directCheck = Invoke-UpdaterCase -Name 'direct-check' -Tag 'v1.0.5.0' -Check $true -NoProxy $true
  Assert-Equal $directCheck.Code 0 $directCheck.Output
  Assert-Equal ($directCheck.Output | ConvertFrom-Json).product_version '1.0.5.0' 'Direct check version'
  Assert-Equal @(Get-Content -LiteralPath $directCheck.Fixture.directRequests).Count 1 'Direct check requests'
  Assert-Equal $directCheck.InvokedInstaller $false 'Direct check read-only'
  $directUpdate = Invoke-UpdaterCase -Name 'direct-update' -Tag 'v1.0.5.0' -Current '1.0.4.0' -NoProxy $true -Assets $versioned
  Assert-Equal $directUpdate.Code 0 $directUpdate.Output
  Assert-Equal @(Get-Content -LiteralPath $directUpdate.Fixture.directRequests).Count 3 'Direct update requests'
  Assert-Equal $directUpdate.InvokedInstaller $true 'Direct update installer'
  $badDirect = Invoke-UpdaterCase -Name 'direct-checksum-rejection' -Tag 'v1.0.5.0' -Current '1.0.4.0' -NoProxy $true -Assets $versioned -CorruptHash $true
  if ($badDirect.Code -eq 0) { throw 'Direct update accepted an invalid MSI checksum' }
  Assert-Equal $badDirect.InvokedInstaller $false 'Direct update rejects corrupt MSI'
  Write-Output 'Updater version, installer asset, and explicit direct network route checks passed (36 cases, Windows PowerShell).'
}
finally {
  $resolvedRoot = [IO.Path]::GetFullPath($testRoot)
  $tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
  if (-not $resolvedRoot.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to remove test directory outside the temp directory: $resolvedRoot"
  }
  Remove-Item -LiteralPath $resolvedRoot -Recurse -Force
}
