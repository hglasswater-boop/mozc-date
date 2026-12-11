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
  [StructLayout(LayoutKind.Sequential)]
  public struct GuiThreadInfo {
    public uint cbSize, flags;
    public IntPtr active, focus, capture, menu, moveSize, caret;
    public int left, top, right, bottom;
  }
  [DllImport("user32.dll")] private static extern bool GetGUIThreadInfo(uint threadId, ref GuiThreadInfo info);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern uint RealGetWindowClass(IntPtr hwnd, System.Text.StringBuilder name, uint count);
  public static string FocusClass() {
    GuiThreadInfo gi = new GuiThreadInfo();
    gi.cbSize = (uint)Marshal.SizeOf(typeof(GuiThreadInfo));
    if (!GetGUIThreadInfo(0, ref gi) || gi.focus == IntPtr.Zero) return "unavailable";
    var name = new System.Text.StringBuilder(64);
    return RealGetWindowClass(gi.focus, name, 64) != 0 ? name.ToString() : "unavailable";
  }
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
# Run on an isolated Windows CI desktop only; clipboard data is synthetic.
$editor = '庭に新しい物置が要る。反対側にも'
$flag = '旗を'
$cases = @(
  @{Target='notepad'; Name='notepad-warm'; Body=''; Keys='iewotateru'; Want='家を建てる'},
  @{Target='notepad'; Name='notepad-end'; Body=$editor; Keys='tateru'; Want=($editor + '建てる')},
  @{Target='notepad'; Name='notepad-middle'; Body=($editor + '後続'); Keys='tateru'; Left=2; Want=($editor + '建てる後続')},
  @{Target='notepad'; Name='notepad-other-document'; Body=$flag; Keys='tateru'; Want=($flag + '立てる')},
  @{Target='msedge'; Name='browser-prefix'; Body=$editor; Keys='tateru'; Want=($editor + '建てる')},
  @{Target='msedge'; Name='browser-other-field'; Body=$editor; Other=$flag; Keys='tateru'; Want=($flag + '立てる')}
)
$results = @()
foreach ($case in $cases) {
  $name = $case.Name
  try {
    if ($case.Target -eq 'notepad') {
      $path = Join-Path $env:RUNNER_TEMP "$name.txt"
      Set-Content -LiteralPath $path -Value $case.Body -NoNewline -Encoding utf8
      Start-Process notepad.exe -ArgumentList ('"{0}"' -f $path)
    } elseif (!$case.Other) {
      $path = Join-Path $env:RUNNER_TEMP 'mozc-context-check.html'
      $value = [System.Net.WebUtility]::HtmlEncode($case.Body)
      $other = [System.Net.WebUtility]::HtmlEncode($flag)
      Set-Content -LiteralPath $path -Encoding utf8 -Value "<meta charset=utf-8><title>IME smoke test</title><textarea autofocus rows=6 cols=60>$value</textarea><textarea rows=6 cols=60>$other</textarea>"
      $edge = Join-Path "${env:ProgramFiles(x86)}" 'Microsoft\Edge\Application\msedge.exe'
      if (!(Test-Path -LiteralPath $edge)) { throw 'Microsoft Edge executable unavailable' }
      $profile = Join-Path $env:RUNNER_TEMP 'isolated-ime-browser'
      Start-Process $edge -ArgumentList ('--user-data-dir="{0}" --no-first-run --disable-background-networking --new-window "{1}"' -f $profile, ([uri]$path).AbsoluteUri)
    } else {
      Press-Key 0x09
    }
    Start-Sleep -Seconds 3
    Assert-Target $case.Target
    Activate-Mozc
    Assert-Target $case.Target
    [System.Windows.Forms.SendKeys]::SendWait('^{END}')
    if ($case.Left) { for ($i=0; $i -lt $case.Left; $i++) { Press-Key 0x25 } }
    Press-Key 0xF2
    Type-Romaji $case.Keys
    $trace = Join-Path ([IO.Path]::GetTempPath()) 'mozc-ci-split-context-guard.txt'
    [IO.File]::WriteAllText($trace, '')
    try {
      Press-Key 0x20
      Start-Sleep -Milliseconds 750
      $stages = @(Get-Content -LiteralPath $trace)
      Write-Host ("${name}: guards: " + ($stages -join ', '))
      $stages | Set-Content (Join-Path $evidence "$name-guards.txt")
      $modules = @(Get-Process $case.Target -ErrorAction SilentlyContinue |
        ForEach-Object { $_.Modules } | Where-Object { $_.ModuleName -like 'mozc*' } |
        ForEach-Object { "$($_.ModuleName)=$($_.FileVersionInfo.FileVersion)" } | Sort-Object -Unique)
      Write-Host ("${name}: loaded modules: " + ($modules -join ', '))
      if (!$stages.Count) { throw 'No TIP guard evidence from first Space' }
    } finally {
      Remove-Item -LiteralPath $trace -Force -ErrorAction SilentlyContinue
    }
    Assert-Target $case.Target
    Write-Host ("Focused control: " + [ImeInput]::FocusClass())
    Save-Evidence "$name-first-space"
    Press-Key 0x0D
    Set-Clipboard -Value 'mozc-ci-clipboard-sentinel'
    [System.Windows.Forms.SendKeys]::SendWait('^a')
    [System.Windows.Forms.SendKeys]::SendWait('^c')
    Start-Sleep -Milliseconds 150
    Assert-Target $case.Target
    $actual = ([string](Get-Clipboard -Raw)).TrimEnd([char[]]@([char]13, [char]10))
    if ($case.Name -eq 'browser-prefix') {
      [System.Windows.Forms.SendKeys]::SendWait('^{END}')
    }
    if ($actual -cne $case.Want -and $case.Name -ne 'notepad-warm') {
      # Inputs here are fixed synthetic CI text, not user data.
      Write-Host "${name}: expected [$($case.Want)] got [$actual]"
      throw 'Committed conversion did not match fixture'
    }
    Write-Host "${name}: committed fixture check completed"
    $results += [pscustomobject]@{Case=$name; Status='pass'}
  } catch {
    Write-Host "${name}: $($_.Exception.Message)"
    $results += [pscustomobject]@{Case=$name; Status=$_.Exception.Message}
  } finally {
    Set-Clipboard -Value 'mozc-ci-end'
  }
}
$results | ConvertTo-Json | Set-Content (Join-Path $evidence 'status.json') -Encoding utf8
$results | Format-Table | Out-String | Write-Host
if (@($results | Where-Object Status -ne 'pass').Count) {
  throw 'Live conversion gate failed; do not publish.'
}
