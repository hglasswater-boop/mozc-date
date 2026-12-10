$ErrorActionPreference = 'Stop'
$evidence = Join-Path $PWD 'ime-evidence'
New-Item $evidence -ItemType Directory -Force | Out-Null
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class ImeInput {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
'@
function Save-Evidence([string] $name) {
  $screen = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
  $bitmap = [System.Drawing.Bitmap]::new($screen.Width, $screen.Height)
  $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
  try {
    $graphics.CopyFromScreen($screen.Location, [Drawing.Point]::Empty, $screen.Size)
    $bitmap.Save((Join-Path $evidence "$name.png"), [Drawing.Imaging.ImageFormat]::Png)
  } finally { $graphics.Dispose(); $bitmap.Dispose() }
}
function Get-ForegroundProcess {
  [uint32]$processId = 0
  [void][ImeInput]::GetWindowThreadProcessId([ImeInput]::GetForegroundWindow(), [ref]$processId)
  Get-Process -Id $processId -ErrorAction SilentlyContinue
}
function Assert-Target([string] $target) {
  if ((Get-ForegroundProcess).ProcessName -ne $target) {
    throw "Foreground is not the synthetic test target: $target"
  }
}
function Press-Key([byte] $vk) {
  [ImeInput]::keybd_event($vk, 0, 0, [UIntPtr]::Zero)
  [ImeInput]::keybd_event($vk, 0, 2, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 80
}
function Type-Romaji([string] $text) {
  foreach ($letter in $text.ToUpperInvariant().ToCharArray()) { Press-Key ([byte]$letter) }
}
function Activate-Mozc {
  & .\activate-mozc.exe 2>&1 | Tee-Object -FilePath (Join-Path $evidence 'activation.txt') -Append
  if ($LASTEXITCODE -ne 0) { throw 'Mozc could not be positively identified as the active TSF profile' }
  Start-Sleep -Milliseconds 400
}
$editor = '庭に新しい物置が要る。反対側にも'
$cases = @(
  @{Target='notepad'; Name='notepad-editor-prefix'; Body=$editor; Keys='tateru'},
  @{Target='notepad'; Name='notepad-editor-middle'; Body=($editor + '後続'); Keys='tateru'; Left=2},
  @{Target='notepad'; Name='notepad-composition-only'; Body=''; Keys='iewotateru'},
  @{Target='msedge'; Name='browser-editor-prefix'; Body=$editor; Keys='tateru'},
  @{Target='msedge'; Name='browser-composition-only'; Body=''; Keys='iewotateru'}
)
$trace = Join-Path ([System.IO.Path]::GetTempPath()) 'mozc-ci-synthetic-prefix-stage.txt'
$results = @()
foreach ($case in $cases) {
  $name = $case.Name
  try {
    if ($case.Target -eq 'notepad') {
      $path = Join-Path $env:RUNNER_TEMP "$name.txt"
      Set-Content -LiteralPath $path -Value $case.Body -NoNewline -Encoding utf8
      Start-Process notepad.exe -ArgumentList ('"{0}"' -f $path)
    } else {
      $path = Join-Path $env:RUNNER_TEMP "$name.html"
      $value = [System.Net.WebUtility]::HtmlEncode($case.Body)
      Set-Content -LiteralPath $path -Encoding utf8 -Value "<meta charset=utf-8><title>IME smoke test</title><textarea autofocus rows=6 cols=60>$value</textarea>"
      $edge = Join-Path "${env:ProgramFiles(x86)}" 'Microsoft\Edge\Application\msedge.exe'
      if (!(Test-Path -LiteralPath $edge)) { throw 'Microsoft Edge executable unavailable' }
      $profile = Join-Path $env:RUNNER_TEMP 'isolated-ime-browser'
      Start-Process $edge -ArgumentList ('--user-data-dir="{0}" --no-first-run --disable-background-networking --new-window "{1}"' -f $profile, ([uri]$path).AbsoluteUri)
    }
    Start-Sleep -Seconds 3
    Assert-Target $case.Target
    Activate-Mozc
    Assert-Target $case.Target
    [System.Windows.Forms.SendKeys]::SendWait('^{END}')
    if ($case.Left) { for ($i=0; $i -lt $case.Left; $i++) { Press-Key 0x25 } }
    Press-Key 0xF2
    Assert-Target $case.Target
    Type-Romaji $case.Keys
    [System.IO.File]::WriteAllText($trace, '')
    try {
      Press-Key 0x20
      Start-Sleep -Milliseconds 700
      $stages = @(Get-Content -LiteralPath $trace | Where-Object { $_ })
      if (!$stages.Count) { throw 'First Space did not capture a TIP prefix stage' }
      Write-Host ("${name}: " + ($stages -join ', '))
      $stages | Set-Content (Join-Path $evidence "$name-stage.txt") -Encoding ascii
    } finally {
      Remove-Item -LiteralPath $trace -Force -ErrorAction SilentlyContinue
    }
    Assert-Target $case.Target
    Save-Evidence "$name-first-space"
    Press-Key 0x20
    Start-Sleep -Milliseconds 600
    Assert-Target $case.Target
    Save-Evidence $name
    Press-Key 0x1B
    Press-Key 0x1B
    $results += [pscustomobject]@{Case=$name; Status='screenshot captured; manual footer review required'}
  } catch {
    $results += [pscustomobject]@{Case=$name; Status=$_.Exception.Message}
    if ((Get-ForegroundProcess).ProcessName -eq $case.Target) { Save-Evidence "$name-blocked" }
  }
}
$results | ConvertTo-Json | Set-Content (Join-Path $evidence 'status.json') -Encoding utf8
$results | Format-Table | Out-String | Write-Host
if (($results.Status -like 'screenshot captured*').Count -ne $cases.Count) {
  throw 'One or more live probes could not gather evidence. See status.json; do not interpret a screenshot as a passed test.'
}
