param([Parameter(Mandatory=$true)][ValidateSet('off','150','200','250')][string]$Mode)
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or
    $env:GITHUB_REPOSITORY -ne 'hglasswater-boop/mozc-date' -or
    $env:GITHUB_REF -ne 'refs/heads/experiment/popup-latency-matrix-v107') { throw 'Isolated Windows CI only' }
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, System.Windows.Forms
$tool = @($env:ProgramFiles, ${env:ProgramFiles(x86)}) | Where-Object { $_ } |
  Select-Object -Unique | ForEach-Object { Join-Path $_ 'Mozc/mozc_tool.exe' } |
  Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (!$tool) { throw 'Installed settings application not found' }
function Open-ConversionSettings {
  $p = Start-Process -FilePath $tool -ArgumentList '--mode=config_dialog' -PassThru
  for ($i = 0; $i -lt 60; $i++) {
    $p.Refresh()
    if ($p.MainWindowHandle -ne [IntPtr]::Zero) { break }
    if ($p.HasExited) { throw 'Settings process exited before showing a window' }
    Start-Sleep -Milliseconds 200
  }
  if ($p.MainWindowHandle -eq [IntPtr]::Zero) { throw 'No settings window handle' }
  $win = [System.Windows.Automation.AutomationElement]::FromHandle($p.MainWindowHandle)
  $tab = @(Get-Nodes $win | Where-Object { $_.Current.Name -eq '変換' -and $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::TabItem })
  if ($tab.Count -ne 1) { throw 'Conversion tab not exposed uniquely' }
  $tab[0].GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern).Select()
  Start-Sleep -Milliseconds 350
  @{Process=$p; Window=$win; Tab=$tab[0]}
}
function Get-Nodes($el) {
  foreach ($n in $el.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)) { $n }
}
function Get-Controls($win) {
  $ns = @(Get-Nodes $win)
  $box = @($ns | Where-Object { $_.Current.Name -match '文脈.*AI変換' -and $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::CheckBox })
  $wait = @($ns | Where-Object { $_.Current.Name -match '結果を待つ' -and $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::CheckBox })
  $ok = @($ns | Where-Object { $_.Current.Name.Trim().Replace('&','') -match '^(?:OK|確定) -and $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Button })
  $ed = @($ns | Where-Object { $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Edit -and $_.Current.IsEnabled })
  if ($box.Count -ne 1 -or $wait.Count -ne 1 -or $ok.Count -ne 1) { throw "Unexpected settings controls: AI=$($box.Count), wait=$($wait.Count), save=$($ok.Count)" }
  @{AI=$box[0]; Wait=$wait[0]; OK=$ok[0]; Edits=$ed}
}
function Ensure-Toggle($e,[bool]$on,[bool]$apply) {
  $q = $e.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
  $wanted = if ($on) {'On'} else {'Off'}
  if ($apply -and "$($q.Current.ToggleState)" -ne $wanted) {
    $q.Toggle()
    Start-Sleep -Milliseconds 250
  }
  if ("$($q.Current.ToggleState)" -ne $wanted) { throw "AI setting UI did not reflect $wanted" }
}
function Read-Spin($controls) {
  $spinCandidates = @(foreach ($ed in $controls.Edits) {
    $vp = $null
    if ($ed.TryGetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern,[ref]$vp)) {
      $val = $vp.Current.Value
      if ($val -match '^\s*(\d[.,]\d\d)\s*(?:秒|s)?\s*$') {
        @{Edit=$ed; Text=$Matches[1].Replace(',','.'); Pattern=$vp}
      }
    }
  })
  if ($spinCandidates.Count -ne 1) { throw "Timeout edit not uniquely identified on conversion tab: $($spinCandidates.Count)" }
  $spinCandidates[0]
}
foreach ($apply in @($true,$false)) {
  $settings = Open-ConversionSettings
  try {
    $controls = Get-Controls $settings.Window
    Ensure-Toggle $controls.AI ($Mode -ne 'off') $apply
    if ($Mode -ne 'off') {
      Ensure-Toggle $controls.Wait $true $apply
      $wanted = ([int]$Mode / 1000.0).ToString('F2',[Globalization.CultureInfo]::InvariantCulture)
      $spin = Read-Spin (Get-Controls $settings.Window)
      if ($apply -and $spin.Text -ne $wanted) {
        $spin.Edit.SetFocus()
        [System.Windows.Forms.SendKeys]::SendWait('^a')
        [System.Windows.Forms.SendKeys]::SendWait($wanted)
        [System.Windows.Forms.SendKeys]::SendWait('{TAB}')
        Start-Sleep -Milliseconds 250
      }
      if ((Read-Spin (Get-Controls $settings.Window)).Text -cne $wanted) { throw "Timeout did not display $wanted seconds" }
    }
    if ($apply) {
      $controls.OK.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
      if (!$settings.Process.WaitForExit(6000)) { throw 'Settings did not close after save' }
    } else {
      Write-Host "Configuration independently reopened and verified: $Mode"
    }
  } finally {
    $settings.Process.Refresh()
    if (!$settings.Process.HasExited) {
      [void]$settings.Process.CloseMainWindow()
      if (!$settings.Process.WaitForExit(5000)) { throw 'Settings window did not close' }
    }
  }
}
 -and $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Button })
  $ed = @($ns | Where-Object { $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Edit -and $_.Current.IsEnabled })
  if ($box.Count -ne 1 -or $wait.Count -ne 1 -or $ok.Count -ne 1) { throw 'Unexpected conversion settings controls' }
  @{AI=$box[0]; Wait=$wait[0]; OK=$ok[0]; Edits=$ed}
}
function Ensure-Toggle($e,[bool]$on,[bool]$apply) {
  $q = $e.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
  $wanted = if ($on) {'On'} else {'Off'}
  if ($apply -and "$($q.Current.ToggleState)" -ne $wanted) {
    $q.Toggle()
    Start-Sleep -Milliseconds 250
  }
  if ("$($q.Current.ToggleState)" -ne $wanted) { throw "AI setting UI did not reflect $wanted" }
}
function Read-Spin($controls) {
  $spinCandidates = @(foreach ($ed in $controls.Edits) {
    $vp = $null
    if ($ed.TryGetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern,[ref]$vp)) {
      $val = $vp.Current.Value
      if ($val -match '^\s*(\d[.,]\d\d)\s*(?:秒|s)?\s*$') {
        @{Edit=$ed; Text=$Matches[1].Replace(',','.'); Pattern=$vp}
      }
    }
  })
  if ($spinCandidates.Count -ne 1) { throw "Timeout edit not uniquely identified on conversion tab: $($spinCandidates.Count)" }
  $spinCandidates[0]
}
foreach ($apply in @($true,$false)) {
  $settings = Open-ConversionSettings
  try {
    $controls = Get-Controls $settings.Window
    Ensure-Toggle $controls.AI ($Mode -ne 'off') $apply
    if ($Mode -ne 'off') {
      Ensure-Toggle $controls.Wait $true $apply
      $wanted = ([int]$Mode / 1000.0).ToString('F2',[Globalization.CultureInfo]::InvariantCulture)
      $spin = Read-Spin (Get-Controls $settings.Window)
      if ($apply -and $spin.Text -ne $wanted) {
        $spin.Edit.SetFocus()
        [System.Windows.Forms.SendKeys]::SendWait('^a')
        [System.Windows.Forms.SendKeys]::SendWait($wanted)
        [System.Windows.Forms.SendKeys]::SendWait('{TAB}')
        Start-Sleep -Milliseconds 250
      }
      if ((Read-Spin (Get-Controls $settings.Window)).Text -cne $wanted) { throw "Timeout did not display $wanted seconds" }
    }
    if ($apply) {
      $controls.OK.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
      if (!$settings.Process.WaitForExit(6000)) { throw 'Settings did not close after save' }
    } else {
      Write-Host "Configuration independently reopened and verified: $Mode"
    }
  } finally {
    $settings.Process.Refresh()
    if (!$settings.Process.HasExited) {
      [void]$settings.Process.CloseMainWindow()
      if (!$settings.Process.WaitForExit(5000)) { throw 'Settings window did not close' }
    }
  }
}
