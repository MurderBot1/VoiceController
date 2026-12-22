# Throwaway window for tests/test_app_live.cpp. Run it, then: $env:VC_LIVE_UI_TEST="VC scratch window"; vc_tests.exe
# For tests/test_teach_live.cpp use $env:VC_LIVE_TEACH_TEST instead (one test per scratch window).
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
$f = New-Object Windows.Forms.Form -Property @{ Text = "VC scratch window"; ClientSize = '520,420'; StartPosition = 'CenterScreen'; TopMost = $true }
function New-Control($type, $x, $y, $w, $h, $props) {
    $c = New-Object "Windows.Forms.$type" -Property $props
    $c.SetBounds($x, $y, $w, $h); $c
}
$script:clicks = 0
$menu = New-Object Windows.Forms.MenuStrip
$actions = $menu.Items.Add("Actions")
$status = New-Control Label 10 390 500 20 @{ Text = "status" }
$hi = $actions.DropDownItems.Add("Say hi"); $hi.add_Click({ $status.Text = "hi" })
$button = New-Control Button 10 35 100 28 @{ Text = "Press me" }
$check = New-Control CheckBox 130 38 100 22 @{ Text = "Agree" }
$delete = New-Control Button 250 35 100 28 @{ Text = "Delete file" }
$button.add_Click({ $script:clicks++; $status.Text = "clicked=$($script:clicks) agree=$($check.Checked)" })
$check.add_CheckedChanged({ $status.Text = "clicked=$($script:clicks) agree=$($check.Checked)" })
$l1 = New-Control Label 10 75 60 20 @{ Text = "Notes" }
$notes = New-Control TextBox 80 72 300 22 @{}
$l2 = New-Control Label 10 105 60 20 @{ Text = "Secret" }
$secret = New-Control TextBox 80 102 300 22 @{ UseSystemPasswordChar = $true }
$list = New-Control ListBox 10 135 150 90 @{}
[void]$list.Items.AddRange(@("Alpha", "Beta", "Gamma"))
$tree = New-Control TreeView 180 135 180 90 @{}
[void]$tree.Nodes.Add("Root node").Nodes.Add("Child node")
$tabs = New-Control TabControl 10 240 500 140 @{}
$p1 = New-Object Windows.Forms.TabPage -Property @{ Text = "First tab" }
$p2 = New-Object Windows.Forms.TabPage -Property @{ Text = "Second tab" }
$p2.Controls.Add((New-Control Button 10 10 120 28 @{ Text = "On page two" }))
$tabs.TabPages.AddRange(@($p1, $p2))
$f.Controls.AddRange(@($button, $check, $delete, $l1, $notes, $l2, $secret, $list, $tree, $tabs, $status, $menu))
$f.MainMenuStrip = $menu
$timer = New-Object Windows.Forms.Timer -Property @{ Interval = 90000 }   # never outlive a test run by much
$timer.add_Tick({ $f.Close() }); $timer.Start()
[Windows.Forms.Application]::Run($f)
