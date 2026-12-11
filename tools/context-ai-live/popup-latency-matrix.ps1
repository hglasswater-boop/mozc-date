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
        for (int y = 1; y < 8; ++y)
          for (int x = 1; x < 6; ++x)
            hash = hash * 31 + GetPixel(mem, width*x/6, height*y/8);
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
function Save-Screen([string]$name) {
  $screen = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
  $bmp = [System.Drawing.Bitmap]::new($screen.Width, $screen.Height)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  try {
    $g.CopyFromScreen($screen.Location, [Drawing.Point]::Empty, $screen.Size)
    $bmp.Save((Join-Path $out "$name.png"), [Drawing.Imaging.ImageFormat]::Png)
  } finally { $g.Dispose(); $bmp.Dispose() }
}

if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or
    $env:GITHUB_REPOSITORY -ne 'hglasswater-boop/mozc-date' -or
    $env:GITHUB_REF -ne 'refs/heads/experiment/popup-latency-matrix-v107') { throw 'Isolated Windows CI only' }
$out = (New-Item -ItemType Directory -Path ime-evidence -Force).FullName
$rows = [Collections.Generic.List[object]]::new()
$cfg = Join-Path $env:LOCALAPPDATA 'Mozc/config1.db'
New-Item -ItemType Directory -Path (Split-Path $cfg) -Force | Out-Null
if ((Test-Path $cfg) -and (Get-Item $cfg).Length -ne 0) { throw 'Expected fresh disposable profile' }
$roots = @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ } | Select-Object -Unique
$servers = @($roots | ForEach-Object { Join-Path $_ 'Mozc/mozc_server.exe' } | Where-Object { Test-Path $_ })
if ($servers.Count -ne 1 -or (Get-Item $servers[0]).VersionInfo.FileVersion -ne '101.0.7.0') { throw 'Wrong baseline version' }
$edge = Join-Path "${env:ProgramFiles(x86)}" 'Microsoft/Edge/Application/msedge.exe'
$variants = @(
  @{Name='off'; Hex='d01900'},
  @{Name='150'; Hex='d01901e0199601'},
  @{Name='200'; Hex='d01901e019c801'},
  @{Name='250'; Hex='d01901e019fa01'}
)
try {
  foreach ($target in @('notepad','msedge')) {
    $order = if ($target -eq 'notepad') { @(0,2,1,3) } else { @(3,1,2,0) }
    foreach ($v in $order) {
      $variant = $variants[$v]
      Get-Process -Name notepad,msedge,mozc_server,mozc_renderer -ErrorAction SilentlyContinue | Stop-Process -Force
      Start-Sleep -Milliseconds 500
      [IO.File]::WriteAllBytes($cfg,[Convert]::FromHexString($variant.Hex))
      if ([Convert]::ToHexString([IO.File]::ReadAllBytes($cfg)) -ine $variant.Hex) { throw 'Could not verify CI profile bytes' }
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
      $texts = @('iewotateru','hatawotateru','iewotateru','hatawotateru','iewotateru','hatawotateru','kyou')
      for ($i = 0; $i -lt $texts.Count; $i++) {
        Assert-Foreground $target
        if ([CandidateProbe]::Visible()) { throw 'Stale popup before typing' }
        foreach ($letter in $texts[$i].ToUpperInvariant().ToCharArray()) { Tap ([byte]$letter) }
        Start-Sleep -Milliseconds 350
        $preexisting = [CandidateProbe]::Visible()
        Assert-Foreground $target
        $ms = [CandidateProbe]::Measure(2500)
        $name = "$target-$($variant.Name)-$i"
        Assert-Foreground $target
        Start-Sleep -Milliseconds 350
        Save-Screen $name
        Tap 0x0D
        Set-Clipboard -Value 'mozc-synthetic-sentinel'
        [System.Windows.Forms.SendKeys]::SendWait('^a')
        [System.Windows.Forms.SendKeys]::SendWait('^c')
        Start-Sleep -Milliseconds 120
        Assert-Foreground $target
        $top = ([string](Get-Clipboard -Raw)).Trim()
        [System.Windows.Forms.SendKeys]::SendWait('{BACKSPACE}')
        Start-Sleep -Milliseconds 150
        $kind = if ($i -eq 0) {'first'} elseif ($i -eq 6) {'date-control'} else {'warm'}
        $want = if ($texts[$i] -eq 'iewotateru') {'家を建てる'} elseif ($texts[$i] -eq 'hatawotateru') {'旗を立てる'} else {''}
        $o = [pscustomobject]@{target=$target;mode=$variant.Name;sample=$i;kind=$kind;preexisting=$preexisting;ms=[Math]::Round($ms,1);matches_fixture=($(if ($want -ne '') { $top -ceq $want } else { $top -match '\d{4}[/年-]\d{1,2}[/月-]\d{1,2}' }));case=$texts[$i]}
        $rows.Add($o)
        Write-Host ($o | ConvertTo-Json -Compress)
      }
    }
  }
  if ($rows.Count -ne 56) { throw 'Incomplete timing matrix' }
} finally {
  $rows | Export-Csv -NoTypeInformation (Join-Path $out 'popup-times.csv')
  Set-Clipboard -Value 'mozc-ci-end'
}
