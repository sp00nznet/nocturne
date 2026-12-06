# tools/vmrun.ps1: one headless, muted run on a netlab test VM, started over
# SSH. The game is at -Game, the host at -Exe. The host's own arguments are
# read from <Out>\<Name>.args (one line: quoting through ssh mangles them).
# Output goes to <Out>\<Name>.log (and the --shot files it names); the run is
# stopped after -Secs whatever happens.
# -Desktop: on the VM's own logged-on desktop instead, through a scheduled
# task (a process started over SSH is in session 0, where Direct3D 9 finds no
# adapter and the game falls back to its software renderer).
#   powershell -File vmrun.ps1 -Name boot -Secs 90 [-Desktop]
param([string]$Name = 'run', [int]$Secs = 90, [switch]$Desktop,
      [string]$Game = 'C:\netlab\nocturne-cd', [string]$Exe = 'C:\netlab\nocturne-run\nocturne_recomp.exe',
      [string]$Out = 'C:\netlab\nocturne-run')
$env:PCRECOMP_MUTE = '1'
$log = Join-Path $Out "$Name.log"
$extra = ''
$argFile = Join-Path $Out "$Name.args"
if (Test-Path $argFile) { $extra = (Get-Content $argFile -Raw).Trim() }
if ($Desktop) {
    $cmd = Join-Path $Out 'run-desktop.cmd'
    Set-Content $cmd -Encoding ascii ("@set PCRECOMP_MUTE=1`r`n@cd /d `"$Out`"`r`n" +
        "@`"$Exe`" --run --game `"$Game`" $extra > `"$log`" 2> `"$log.err`"`r`n")
    schtasks /Create /TN netlab-nocturne /TR $cmd /SC ONCE /ST 23:59 /IT /F | Out-Null
    schtasks /Run /TN netlab-nocturne | Out-Null
    $t0 = Get-Date
    Start-Sleep 5
    while (((Get-Date) - $t0).TotalSeconds -lt $Secs -and (Get-Process nocturne_recomp -ErrorAction SilentlyContinue)) { Start-Sleep 2 }
    Get-Process nocturne_recomp -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    schtasks /End /TN netlab-nocturne 2>$null | Out-Null
    schtasks /Change /TN netlab-nocturne /DISABLE 2>$null | Out-Null   # else its 23:59 trigger starts the game again
    Start-Sleep 1
    Add-Content $log ("[vmrun] desktop run ended after {0:n0} s" -f ((Get-Date) - $t0).TotalSeconds)
    exit 0
}
$a = "--run --headless --game `"$Game`" $extra"
$p = Start-Process -FilePath $Exe -ArgumentList $a -WorkingDirectory $Out -PassThru -NoNewWindow `
     -RedirectStandardOutput $log -RedirectStandardError "$log.err"
$null = $p.Handle   # else ExitCode reads empty after the wait
$t0 = Get-Date
if (-not $p.WaitForExit($Secs * 1000)) {
    Add-Content $log "[vmrun] still running after $Secs s: stopped"
}
# The host and its relaunched children (the headless desktop, the held image).
Get-Process nocturne_recomp -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Add-Content $log ("[vmrun] exit {0} after {1:n0} s" -f $p.ExitCode, ((Get-Date) - $t0).TotalSeconds)
