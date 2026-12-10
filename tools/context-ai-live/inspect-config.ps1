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
  for ($i = 0; $i -lt 30 -and $p.MainWindowHandle -eq [IntPtr]::Zero; $i++) {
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
  $nodes = $window.FindAll($scope, $all)
  $box = @($nodes | Where-Object { $_.Current.Name -match '文脈.*AI変換' -and $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::CheckBox }) | Select-Object -First 1
  if (!$box) { throw 'AI checkbox not exposed to Windows accessibility' }
  $observed = $box.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Current.ToggleState
  "Requested=$env:MOZC_SMOKE_AI Observed=$observed" | Tee-Object -FilePath $report
} catch {
  "Requested=$env:MOZC_SMOKE_AI Observed=unavailable Reason=$($_.Exception.Message)" | Tee-Object -FilePath $report
  throw
} finally {
  $p.Refresh()
  if (!$p.HasExited) { [void]$p.CloseMainWindow() }
}
