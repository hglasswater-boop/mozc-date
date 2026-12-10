$ErrorActionPreference = 'Stop'
$evidence = Join-Path $PWD 'ime-evidence'
New-Item $evidence -ItemType Directory -Force | Out-Null
$report = Join-Path $evidence 'config-ui.txt'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$dirs = @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ } | Select-Object -Unique
$tool = $dirs | ForEach-Object { Join-Path $_ 'Mozc/mozc_tool.exe' } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (!$tool) { throw 'Installed settings application not found' }
function Find-Element($window, [string]$name, $type) {
  $nodes = $window.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition)
  return $nodes | Where-Object { $_.Current.Name -match $name -and $_.Current.ControlType -eq $type } | Select-Object -First 1
}
$expected = if ($env:MOZC_SMOKE_AI -eq 'enabled') { 'On' } else { 'Off' }
foreach ($pass in @('set', 'verify')) {
  $p = Start-Process -FilePath $tool -ArgumentList '--mode=config_dialog' -PassThru
  try {
    for ($i = 0; $i -lt 75 -and $p.MainWindowHandle -eq [IntPtr]::Zero; $i++) {
      Start-Sleep -Milliseconds 200
      $p.Refresh()
      if ($p.HasExited) { break }
    }
    if ($p.HasExited -or $p.MainWindowHandle -eq [IntPtr]::Zero) { throw 'No settings window handle' }
    $window = [System.Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
    $tab = Find-Element $window '^変換$' ([System.Windows.Automation.ControlType]::TabItem)
    if (!$tab) { throw 'Conversion tab not exposed' }
    $tab.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Start-Sleep -Milliseconds 300
    $box = Find-Element $window '文脈.*AI変換' ([System.Windows.Automation.ControlType]::CheckBox)
    if (!$box) { throw 'AI checkbox not exposed' }
    $toggle = $box.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
    if ($pass -eq 'set' -and "$($toggle.Current.ToggleState)" -ne $expected) {
      $toggle.Toggle()
      Start-Sleep -Milliseconds 300
    }
    $observed = $toggle.Current.ToggleState
    "Pass=$pass Requested=$expected Observed=$observed" | Tee-Object -FilePath $report -Append
    if ("$observed" -ne $expected) { throw 'Installed AI setting failed verification' }
    if ($pass -eq 'set') {
      $ok = Find-Element $window '^&?(OK|ＯＫ|確定)
  } catch {
    "Pass=$pass Requested=$expected Observed=unavailable Reason=$($_.Exception.Message)" | Tee-Object -FilePath $report -Append
    throw
  } finally {
    $p.Refresh()
    if (!$p.HasExited) {
      [void]$p.CloseMainWindow()
      if (!$p.WaitForExit(5000)) { throw 'Settings app did not close' }
    }
  }
  Start-Sleep -Milliseconds 600
}
 ([System.Windows.Automation.ControlType]::Button)
      if (!$ok -or !$ok.Current.IsEnabled) { throw 'Enabled OK button not exposed' }
      $ok.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
      if (!$p.WaitForExit(7000)) {
        $dialogs = $window.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition)
        $short = @($dialogs | Where-Object { $_.Current.Name -match 'Config|update|設定|失敗|error' } | ForEach-Object { $_.Current.Name } | Select-Object -Unique -First 10)
        throw ('OK did not close settings; dialog: ' + ($short -join ' | '))
      }
    }
  } catch {
    "Pass=$pass Requested=$expected Observed=unavailable Reason=$($_.Exception.Message)" | Tee-Object -FilePath $report -Append
    throw
  } finally {
    $p.Refresh()
    if (!$p.HasExited) {
      [void]$p.CloseMainWindow()
      if (!$p.WaitForExit(5000)) { throw 'Settings app did not close' }
    }
  }
  Start-Sleep -Milliseconds 600
}
