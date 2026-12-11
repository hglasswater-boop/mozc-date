param([string] $ExpectedTimeout = '0.15', [string] $SetTimeout = '')
$ErrorActionPreference = 'Stop'
$evidence = Join-Path $PWD 'ime-evidence'
New-Item $evidence -ItemType Directory -Force | Out-Null
$report = Join-Path $evidence 'config-ui.txt'
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms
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
  if ("$observed" -ne 'On') { throw 'AI setting was not on' }

  function Read-TimeoutElement {
    $allNodes = $window.FindAll($scope, $all)
    $spin = @($allNodes | Where-Object {
      $_.Current.AutomationId -match 'contextModelTimeoutSpinBox' -or
      ($_.Current.Name -match 'AI変換の最大待ち時間' -and
       $_.Current.ControlType -in @([System.Windows.Automation.ControlType]::Spinner,
                                    [System.Windows.Automation.ControlType]::Edit))
    }) | Select-Object -First 1
    if (!$spin) {
      $spin = @($allNodes | Where-Object {
        $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Spinner -and
        !$_.Current.IsOffscreen -and $_.Current.IsEnabled
      }) | Select-Object -First 1
    }
    if (!$spin) { throw 'AI timeout spinner not found in the Conversion tab' }
    $element = $spin
    $pattern = $null
    if ($element.TryGetCurrentPattern([System.Windows.Automation.RangeValuePattern]::Pattern, [ref]$pattern)) {
      return @{Owner=$element; Pattern=$pattern; IsRange=$true; Text=[string]$pattern.Current.Value}
    }
    if (!$element.TryGetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern, [ref]$pattern)) {
      $element = $spin.FindFirst($scope, [System.Windows.Automation.PropertyCondition]::new(
        [System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::Edit))
      if (!$element -or !$element.TryGetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern, [ref]$pattern)) {
        throw 'AI timeout value not exposed'
      }
    }
    return @{Owner=$element; Pattern=$pattern; IsRange=$false; Text=$pattern.Current.Value}
  }
  $field = Read-TimeoutElement
  Write-Host "Expected AI timeout $ExpectedTimeout s; observed [$($field.Text)]"
  if ($field.Text -notmatch ('^' + [regex]::Escape($ExpectedTimeout) + '(?:\s*秒)?
} catch {
  "ExpectedFreshDefault=On Observed=unavailable Reason=$($_.Exception.Message)" | Tee-Object -FilePath $report
  throw
} finally {
  $p.Refresh()
  if (!$p.HasExited) { [void]$p.CloseMainWindow() }
}
)) {
    throw 'Unexpected initial AI wait setting'
  }
  if ($SetTimeout) {
    if ($field.IsRange -and !$field.Pattern.Current.IsReadOnly) {
      $field.Pattern.SetValue([double]::Parse($SetTimeout, [Globalization.CultureInfo]::InvariantCulture))
    } else {
      $field.Owner.SetFocus()
      [System.Windows.Forms.SendKeys]::SendWait('{UP 10}')
      [System.Windows.Forms.SendKeys]::SendWait('{TAB}')
    }
    Start-Sleep -Milliseconds 300
    $changed = Read-TimeoutElement
    if ($changed.Text -notmatch ('^' + [regex]::Escape($SetTimeout) + '(?:\s*秒)?
} catch {
  "ExpectedFreshDefault=On Observed=unavailable Reason=$($_.Exception.Message)" | Tee-Object -FilePath $report
  throw
} finally {
  $p.Refresh()
  if (!$p.HasExited) { [void]$p.CloseMainWindow() }
}
)) {
      throw "Could not set test-only AI timeout: [$($changed.Text)]"
    }
    $buttons = $window.FindAll($scope, $all)
    $ok = @($buttons | Where-Object { $_.Current.Name -in @('OK','確定') -and
      $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Button }) | Select-Object -First 1
    if (!$ok) { throw 'No OK button to save isolated CI settings' }
    $ok.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    if (!$p.WaitForExit(5000)) { throw 'Settings UI did not finish saving' }
    Write-Host "Saved $SetTimeout s on the CI test profile only."
  }

} catch {
  "ExpectedFreshDefault=On Observed=unavailable Reason=$($_.Exception.Message)" | Tee-Object -FilePath $report
  throw
} finally {
  $p.Refresh()
  if (!$p.HasExited) { [void]$p.CloseMainWindow() }
}
