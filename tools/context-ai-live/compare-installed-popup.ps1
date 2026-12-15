param([Parameter(Mandatory=$true)][string]$TrialDll, [Parameter(Mandatory=$true)][string]$TrialServer)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;

public static class CandidateProbe {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern IntPtr FindWindow(string name, string title);
  [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr window);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  private static IntPtr Popup() {
    IntPtr w = FindWindow("MozcCandidateWindow", null);
    if (w == IntPtr.Zero || !IsWindowVisible(w)) return IntPtr.Zero;
    uint pid;
    GetWindowThreadProcessId(w, out pid);
    try { return Process.GetProcessById((int)pid).ProcessName == "mozc_renderer" ? w : IntPtr.Zero; }
    catch (ArgumentException) { return IntPtr.Zero; }
  }
  public static bool Visible() { return Popup() != IntPtr.Zero; }
  [StructLayout(LayoutKind.Sequential)] private struct Rect { public int X, Y, R, B; }
  [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr window, out Rect rect);
  [DllImport("user32.dll")] private static extern IntPtr GetDC(IntPtr window);
  [DllImport("user32.dll")] private static extern int ReleaseDC(IntPtr window, IntPtr dc);
  [DllImport("gdi32.dll")] private static extern IntPtr CreateCompatibleDC(IntPtr dc);
  [DllImport("gdi32.dll")] private static extern IntPtr CreateCompatibleBitmap(IntPtr dc, int w, int h);
  [DllImport("gdi32.dll")] private static extern IntPtr SelectObject(IntPtr dc, IntPtr obj);
  [DllImport("gdi32.dll")] private static extern bool DeleteObject(IntPtr obj);
  [DllImport("gdi32.dll")] private static extern bool DeleteDC(IntPtr dc);
  [DllImport("gdi32.dll")] private static extern bool BitBlt(IntPtr dst, int x, int y, int w, int h, IntPtr src, int sx, int sy, uint op);
  [DllImport("gdi32.dll")] private static extern uint GetPixel(IntPtr dc, int x, int y);
  private static long Signature() {
    IntPtr popup = Popup();
    Rect r;
    if (popup == IntPtr.Zero || !GetWindowRect(popup, out r)) return 0;
    int width = r.R - r.X, height = r.B - r.Y;
    if (width < 10 || height < 10) return 0;
    IntPtr dc = GetDC(IntPtr.Zero);
    if (dc == IntPtr.Zero) return 0;
    IntPtr mem = CreateCompatibleDC(dc), bitmap = CreateCompatibleBitmap(dc, width, height);
    if (mem == IntPtr.Zero || bitmap == IntPtr.Zero) {
      if (bitmap != IntPtr.Zero) DeleteObject(bitmap);
      if (mem != IntPtr.Zero) DeleteDC(mem);
      ReleaseDC(IntPtr.Zero, dc);
      return 0;
    }
    IntPtr prior = SelectObject(mem, bitmap);
    long hash = 17;
    try {
      if (!BitBlt(mem, 0, 0, width, height, dc, r.X, r.Y, 0x00CC0020)) return 0;
      unchecked {
        hash = hash * 31 + width;
        hash = hash * 31 + height;
        for (int y = 1; y < 16; ++y)
          for (int x = 1; x < 12; ++x)
            hash = hash * 31 + GetPixel(mem, width*x/12, height*y/16);
      }
    } finally { SelectObject(mem, prior); DeleteObject(bitmap); DeleteDC(mem); ReleaseDC(IntPtr.Zero, dc); }
    return hash == 0 ? 1 : hash;
  }
  public static double Measure(int windowBudget) {
    // Conversion may replace a visible prediction popup instead of opening
    // a new window. Measure the first stable changed frame in that case.
    long original = Signature(), pending = 0;
    double first = -1.0;
    var stopwatch = Stopwatch.StartNew();
    keybd_event(0x20, 0, 0, UIntPtr.Zero);
    keybd_event(0x20, 0, 2, UIntPtr.Zero);
    while (stopwatch.ElapsedMilliseconds < windowBudget) {
      long current = Signature();
      if (current != 0 && current != original) {
        if (current == pending) return first;
        pending = current;
        first = stopwatch.Elapsed.TotalMilliseconds;
      } else { pending = 0; }
      Thread.Sleep(8);
    }
    return -1.0;
  }
}
'@
function Tap([byte]$vk) {
  [CandidateProbe]::keybd_event($vk, 0, 0, [UIntPtr]::Zero)
  [CandidateProbe]::keybd_event($vk, 0, 2, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 65
}
function Assert-Foreground([string]$target) {
  [uint32]$id = 0
  [void][CandidateProbe]::GetWindowThreadProcessId([CandidateProbe]::GetForegroundWindow(), [ref]$id)
  if ((Get-Process -Id $id).ProcessName -ne $target) { throw "Synthetic $target lost focus" }
}
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or
    $env:GITHUB_REPOSITORY -ne 'hglasswater-boop/mozc-date' -or
    $env:GITHUB_REF -ne 'refs/heads/experiment/context-ai-paired-eval') { throw 'Isolated Windows CI only' }
$out = (New-Item -ItemType Directory -Path ime-evidence -Force).FullName
$rows = [Collections.Generic.List[object]]::new()
$roots = @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ } | Select-Object -Unique
$servers = @($roots | ForEach-Object { Join-Path $_ 'Mozc/mozc_server.exe' } | Where-Object { Test-Path $_ })
if ($servers.Count -ne 1 -or (Get-Item $servers[0]).VersionInfo.FileVersion -ne '101.0.9.0') { throw 'Wrong baseline version' }
$edge = Join-Path "${env:ProgramFiles(x86)}" 'Microsoft/Edge/Application/msedge.exe'
$installed = Join-Path (Split-Path $servers[0]) 'mozc_date_context_ai.dll'
$stockCopy = Join-Path $env:RUNNER_TEMP 'mozc_date_context_ai_stock.dll'
$TrialDll = (Get-Item -LiteralPath $TrialDll).FullName
if ((Get-FileHash $TrialDll).Hash -eq (Get-FileHash $installed).Hash) { throw 'Trial and baseline are identical' }
Copy-Item -LiteralPath $installed -Destination $stockCopy -Force
$stockServer = Join-Path $env:RUNNER_TEMP 'mozc_server_stock.exe'
Copy-Item -LiteralPath $servers[0] -Destination $stockServer -Force
$TrialServer = (Get-Item -LiteralPath $TrialServer).FullName
if ((Get-FileHash $stockServer).Hash -eq (Get-FileHash $TrialServer).Hash) { throw 'Trial server equals baseline' }
# No timeout or AI setting is written. Verify default-on before both arms.
& {
$ErrorActionPreference = 'Stop'
$evidence = Join-Path $PWD 'ime-evidence'
New-Item $evidence -ItemType Directory -Force | Out-Null
$report = Join-Path $evidence 'config-ui.txt'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$dirs = @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ } | Select-Object -Unique
$tool = $dirs | ForEach-Object { Join-Path $_ 'Mozc/mozc_tool.exe' } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (!$tool) { throw 'Installed settings application not found' }
$p = Start-Process -FilePath $tool -ArgumentList '--mode=config_dialog' -PassThru
try {
  for ($i = 0; $i -lt 60 -and $p.MainWindowHandle -eq [IntPtr]::Zero; $i++) {
    Start-Sleep -Milliseconds 200
    $p.Refresh()
  }
  if ($p.MainWindowHandle -eq [IntPtr]::Zero) { throw 'No settings window handle' }
  $window = [System.Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
  $scope = [System.Windows.Automation.TreeScope]::Descendants
  $all = [System.Windows.Automation.Condition]::TrueCondition
  $nodes = $window.FindAll($scope, $all)
  $tab = @($nodes | Where-Object { $_.Current.Name -eq '変換' -and $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::TabItem }) | Select-Object -First 1
  if (!$tab) { throw 'Conversion tab not exposed to Windows accessibility' }
  $tab.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
  Start-Sleep -Milliseconds 300
  $nodes = $window.FindAll($scope, $all)
  $box = @($nodes | Where-Object { $_.Current.Name -match '文脈.*AI変換' -and $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::CheckBox }) | Select-Object -First 1
  if (!$box) { throw 'AI checkbox not exposed to Windows accessibility' }
  $observed = $box.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Current.ToggleState
  "ExpectedFreshDefault=On Observed=$observed" | Tee-Object -FilePath $report
  if ("$observed" -ne 'On') { throw 'Fresh-install AI default was not on' }
} catch {
  "ExpectedFreshDefault=On Observed=unavailable Reason=$($_.Exception.Message)" | Tee-Object -FilePath $report
  throw
} finally {
  $p.Refresh()
  if (!$p.HasExited) { [void]$p.CloseMainWindow(); if (!$p.WaitForExit(5000)) { throw 'Settings did not close' } }
}

}
# Isolated CI only (guarded above). A TSF client can restart the server as
# soon as it exits. Never try to overwrite the mapped executable in place.
function Stop-TestIme {
  foreach ($process in @(Get-Process -Name mozc_server,mozc_renderer -ErrorAction SilentlyContinue)) {
    try {
      $process.Kill()
      [void]$process.WaitForExit(3000)
    } catch { if (!$process.HasExited) { throw } }
  }
}
function Set-TestFiles([string]$exe, [string]$dll) {
  $exeHash = (Get-FileHash -LiteralPath $exe).Hash
  $dllHash = (Get-FileHash -LiteralPath $dll).Hash
  $path = $servers[0]
  if ((Get-FileHash -LiteralPath $path).Hash -ne $exeHash -or
      (Get-FileHash -LiteralPath $installed).Hash -ne $dllHash) {
    # MozcCacheService keeps mozc_server.exe open with FILE_SHARE_READ
    # (src/win32/cache_service/mozc_cache_service.cc). Stop it only during
    # the binary switch, and restore the same state before every measurement.
    $cache = Get-Service -Name MozcCacheService -ErrorAction Stop
    $wasRunning = $cache.Status -eq 'Running'
    try {
      if ($wasRunning) {
        Stop-Service -Name MozcCacheService -ErrorAction Stop
        $cache.WaitForStatus('Stopped', [TimeSpan]::FromSeconds(20))
      }
      Stop-TestIme
      $suffix = [Guid]::NewGuid().ToString('N')
      $parked = "$path.$suffix.disabled"
      $staged = "$path.$suffix.ready"
      [IO.File]::Copy($exe, $staged)
      # Temporarily remove the launch path before stopping the old image.
      for ($attempt=0; $attempt -lt 25; ++$attempt) {
        try { [IO.File]::Move($path, $parked); break }
        catch { if ($attempt -eq 24) { throw }; Stop-TestIme; Start-Sleep -Milliseconds 25 }
      }
      try {
        Stop-TestIme
        [IO.File]::Move($installed, "$installed.$suffix.disabled")
        [IO.File]::Copy($dll, $installed)
        [IO.File]::Move($staged, $path)
      } finally {
        if (!(Test-Path -LiteralPath $installed)) { [IO.File]::Move("$installed.$suffix.disabled", $installed) }
        if (!(Test-Path -LiteralPath $path)) { [IO.File]::Move($parked, $path) }
      }
    } finally {
      if ($wasRunning) {
        Start-Service -Name MozcCacheService -ErrorAction Stop
        $cache.WaitForStatus('Running', [TimeSpan]::FromSeconds(20))
      }
    }
  }
  Stop-TestIme
  if ((Get-FileHash -LiteralPath $path).Hash -ne $exeHash -or
      (Get-FileHash -LiteralPath $installed).Hash -ne $dllHash) { throw 'Selected arm hashes differ' }
}
$variants = @(
  @{Name='baseline'},
  @{Name='trial'}
)
try {
  foreach ($target in @('notepad','msedge')) {
    $order = if ($target -eq 'notepad') { @(0,1) } else { @(1,0) }
    foreach ($v in $order) {
      $variant = $variants[$v]
      Get-Process -Name notepad,msedge -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
      Start-Sleep -Milliseconds 500
      $exe = if ($v -eq 0) { $stockServer } else { $TrialServer }
      $expected = if ($v -eq 0) { $stockCopy } else { $TrialDll }
      Set-TestFiles $exe $expected
      $path = Join-Path $env:RUNNER_TEMP ('popup-' + $target + '-' + $variant.Name)
      if ($target -eq 'notepad') {
        [IO.File]::WriteAllText("$path.txt", '')
        Start-Process notepad.exe -ArgumentList ('"{0}.txt"' -f $path)
      } else {
        [IO.File]::WriteAllText("$path.html", '<meta charset=utf-8><title>IME benchmark</title><textarea autofocus rows=7 cols=60></textarea>')
        Start-Process -FilePath $edge -ArgumentList ('--user-data-dir="{0}.profile" --no-first-run --disable-background-networking --new-window "{1}"' -f $path, ([uri]"$path.html").AbsoluteUri)
      }
      Start-Sleep -Seconds 3
      Assert-Foreground $target
      & .\activate-mozc.exe
      if ($LASTEXITCODE -ne 0) { throw 'Mozc profile activation failed' }
      Start-Sleep -Milliseconds 500
      Tap 0xF2
      $texts = @('iewotateru','hatawotateru','iewotateru','hatawotateru','iewotateru','hatawotateru','iewotateru','fairunikakuga','bure-kigakiku','kyou')
      for ($i = 0; $i -lt $texts.Count; $i++) {
        if ($i -eq 6) { Start-Sleep -Seconds 10 }
        Assert-Foreground $target
        if ([CandidateProbe]::Visible()) { throw 'Stale popup before typing' }
        foreach ($letter in $texts[$i].ToUpperInvariant().ToCharArray()) { if ($letter -eq '-') { Tap 0xBD } else { Tap ([byte]$letter) } }
        Start-Sleep -Milliseconds 350
        $preexisting = [CandidateProbe]::Visible()
        Assert-Foreground $target
        $ms = [CandidateProbe]::Measure(2500)
        $name = "$target-$($variant.Name)-$i"
        Assert-Foreground $target
        Start-Sleep -Milliseconds 350
        if ($ms -lt 0) { Write-Warning "No changed popup for $name" }
        Tap 0x0D
        Set-Clipboard -Value 'mozc-synthetic-sentinel'
        [System.Windows.Forms.SendKeys]::SendWait('^a')
        [System.Windows.Forms.SendKeys]::SendWait('^c')
        Start-Sleep -Milliseconds 120
        Assert-Foreground $target
        $top = ([string](Get-Clipboard -Raw)).Trim()
        [System.Windows.Forms.SendKeys]::SendWait('{BACKSPACE}')
        Start-Sleep -Milliseconds 150
        $kind = if ($i -eq 0) {'first'} elseif ($i -eq 6) {'idle10s'} elseif ($i -eq 9) {'date-control'} elseif ($i -gt 6) {'accuracy'} else {'warm'}
        $want = if ($texts[$i] -eq 'iewotateru') {'家を建てる'} elseif ($texts[$i] -eq 'hatawotateru') {'旗を立てる'} elseif ($i -eq 7) {'ファイルに書くが'} elseif ($i -eq 8) {'ブレーキが効く'} else {''}
        $o = [pscustomobject]@{target=$target;mode=$variant.Name;sample=$i;kind=$kind;preexisting=$preexisting;ms=[Math]::Round($ms,1);matches_fixture=($(if ($want -ne '') { $top -ceq $want } else { $top -ceq '今日' }));case=$texts[$i]}
        $rows.Add($o)
        Write-Host ($o | ConvertTo-Json -Compress)
      }
    }
  }
  if ($rows.Count -ne 40) { throw 'Incomplete timing matrix' }
} finally {
  $rows | Export-Csv -NoTypeInformation (Join-Path $out 'popup-times.csv')
  Get-Process -Name notepad,msedge -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Milliseconds 500
  Set-TestFiles $stockServer $stockCopy
  Set-Clipboard -Value 'mozc-ci-end'
}
