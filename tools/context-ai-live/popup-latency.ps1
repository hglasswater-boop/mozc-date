param([Parameter(Mandatory=$true)][string]$TrialPath)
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
  [DllImport("gdi32.dll")] private static extern uint GetPixel(IntPtr dc, int x, int y);
  private static long Signature() {
    IntPtr popup = Popup();
    Rect r;
    if (popup == IntPtr.Zero || !GetWindowRect(popup, out r)) return 0;
    int width = r.R - r.X, height = r.B - r.Y;
    if (width < 10 || height < 10) return 0;
    IntPtr dc = GetDC(IntPtr.Zero);
    if (dc == IntPtr.Zero) return 0;
    long hash = 17;
    try {
      unchecked {
        hash = hash * 31 + width;
        hash = hash * 31 + height;
        for (int y = 1; y < 8; ++y)
          for (int x = 1; x < 6; ++x)
            hash = hash * 31 + GetPixel(dc, r.X + width*x/6, r.Y + height*y/8);
      }
    } finally { ReleaseDC(IntPtr.Zero, dc); }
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
function Assert-Foreground {
  [uint32]$id = 0
  [void][CandidateProbe]::GetWindowThreadProcessId([CandidateProbe]::GetForegroundWindow(), [ref]$id)
  if ((Get-Process -Id $id).ProcessName -ne 'notepad') { throw 'Synthetic Notepad lost focus' }
}
function Save-Screen([string]$name) {
  $screen = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
  $bmp = [System.Drawing.Bitmap]::new($screen.Width, $screen.Height)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  try {
    $g.CopyFromScreen($screen.Location, [Drawing.Point]::Empty, $screen.Size)
    $bmp.Save((Join-Path $out "$name.png"), [Drawing.Imaging.ImageFormat]::Png)
  } finally { $g.Dispose(); $bmp.Dispose() }
}
$roots = @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ } | Select-Object -Unique
$servers = @($roots | ForEach-Object { Join-Path $_ 'Mozc/mozc_server.exe' } | Where-Object { Test-Path -LiteralPath $_ })
if ($servers.Count -ne 1) { throw 'Expected exactly one test installation' }
$live = Join-Path (Split-Path $servers[0]) 'mozc_date_context_ai.dll'
$baseline = Join-Path $env:RUNNER_TEMP 'popup-baseline.dll'
$trial = (Resolve-Path -LiteralPath $TrialPath).Path
Copy-Item -LiteralPath $live -Destination $baseline
$out = (New-Item -ItemType Directory -Path ime-evidence -Force).FullName
$rows = [Collections.Generic.List[object]]::new()
try {
  $order = @('baseline', 'trial', 'trial', 'baseline')
  for ($pass=0; $pass -lt $order.Count; ++$pass) {
    $variant = $order[$pass]
    Get-Process -Name notepad,mozc_server,mozc_renderer -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 650
    $source = if ($variant -eq 'baseline') { $baseline } else { $trial }
    Copy-Item -LiteralPath $source -Destination $live -Force
    if ((Get-FileHash $live).Hash -ne (Get-FileHash $source).Hash) { throw 'Scorer bytes mismatch' }
    Write-Host "Pass $pass ${variant}: $((Get-FileHash $live).Hash)"
    $path = Join-Path $env:RUNNER_TEMP "mozc-synthetic-popup-$pass.txt"
    [System.IO.File]::WriteAllText($path, '')
    Start-Process notepad.exe -ArgumentList ('"{0}"' -f $path)
    Start-Sleep -Seconds 3
    Assert-Foreground
    & .\activate-mozc.exe
    if ($LASTEXITCODE -ne 0) { throw 'Mozc profile activation failed' }
    Start-Sleep -Milliseconds 500
    Tap 0xF2
    $texts = @('iewotateru','hatawotateru','iewotateru','hatawotateru','iewotateru','hatawotateru','kyou')
    for ($i=0; $i -lt $texts.Count; ++$i) {
      Assert-Foreground
      foreach ($letter in $texts[$i].ToUpperInvariant().ToCharArray()) { Tap ([byte]$letter) }
      $preexisting = [CandidateProbe]::Visible()
      Assert-Foreground
      $ms = [CandidateProbe]::Measure(1500)
      Assert-Foreground
      if ($ms -lt 0) { throw "First candidate popup did not appear: pass $pass sample ${i}: $ms" }
      $kind = if ($i -eq 0) {'first'} elseif ($i -eq 6) {'date-control'} else {'warm'}
      $rows.Add([pscustomobject]@{pass=$pass; variant=$variant; sample=$i; kind=$kind; prediction_preexisting=$preexisting; milliseconds=[Math]::Round($ms,1)})
      if ($i -in @(1,2,6)) {
        Start-Sleep -Milliseconds 120
        Save-Screen "$variant-$pass-$i"
      }
      Tap 0x1B
      Tap 0x1B
      if ([CandidateProbe]::Visible()) { throw 'Candidate popup did not hide on cancellation' }
    }
  }
  foreach ($variant in @('baseline','trial')) {
    $ms = @($rows | Where-Object { $_.variant -eq $variant -and $_.kind -eq 'warm' } | ForEach-Object milliseconds | Sort-Object)
    if ($ms.Count -ne 10) { throw 'Incomplete warm group' }
    $median = ($ms[4]+$ms[5])/2
    Write-Host "$variant popup warm: n=10 median=$median ms range=$($ms[0])..$($ms[9]) ms"
  }
} finally {
  $rows | Export-Csv -NoTypeInformation (Join-Path $out 'popup-times.csv')
  Get-Process -Name notepad,mozc_server,mozc_renderer -ErrorAction SilentlyContinue | Stop-Process -Force
  Start-Sleep -Milliseconds 600
  Copy-Item -LiteralPath $baseline -Destination $live -Force
}
