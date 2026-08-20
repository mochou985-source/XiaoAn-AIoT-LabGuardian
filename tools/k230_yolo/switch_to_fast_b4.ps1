param(
    [int[]]$TrainPids = @(21600, 21868),
    [int]$WaitEpoch = 52
)

$ErrorActionPreference = "Continue"

$RunDir = "E:\Data\baidu\safety_project\runs\k230_yolo\fire_smoke_yolov8n_512"
$RootDir = "E:\Data\baidu\safety_project"
$SwitchLog = "E:\Data\baidu\safety_project\runs\k230_yolo\speed_switch_b4_416_20260713.log"
$OutLog = "E:\Data\baidu\safety_project\runs\k230_yolo\resume_fast_b4_416_20260713.out.log"
$ErrLog = "E:\Data\baidu\safety_project\runs\k230_yolo\resume_fast_b4_416_20260713.err.log"

function Write-SwitchLog {
    param([string]$Message)
    Add-Content -LiteralPath $SwitchLog -Value ("{0} {1}" -f (Get-Date).ToString("yyyy-MM-dd HH:mm:ss"), $Message)
}

Write-SwitchLog "switcher started; wait_epoch=$WaitEpoch pids=$($TrainPids -join ',')"

$Deadline = (Get-Date).AddHours(2)
while ((Get-Date) -lt $Deadline) {
    try {
        $CsvPath = Join-Path $RunDir "results.csv"
        $Csv = Import-Csv -LiteralPath $CsvPath
        if ($Csv.Count -gt 0) {
            $Epoch = [int]$Csv[-1].epoch
            Write-SwitchLog "observed_epoch=$Epoch"
            if ($Epoch -ge $WaitEpoch) {
                break
            }
        }
    } catch {
        Write-SwitchLog "csv_read_failed=$($_.Exception.Message)"
    }
    Start-Sleep -Seconds 20
}

try {
    $Csv = Import-Csv -LiteralPath (Join-Path $RunDir "results.csv")
    $Epoch = [int]$Csv[-1].epoch
    if ($Epoch -lt $WaitEpoch) {
        Write-SwitchLog "deadline_before_wait_epoch; no_switch"
        exit 2
    }
} catch {
    Write-SwitchLog "final_csv_read_failed; no_switch"
    exit 3
}

Write-SwitchLog "stopping_current_training"
foreach ($PidValue in $TrainPids) {
    try {
        $Proc = Get-Process -Id $PidValue -ErrorAction SilentlyContinue
        if ($Proc) {
            Stop-Process -Id $PidValue -Force
            Write-SwitchLog "stopped_pid=$PidValue"
        } else {
            Write-SwitchLog "pid_not_running=$PidValue"
        }
    } catch {
        Write-SwitchLog "stop_failed_pid=$PidValue error=$($_.Exception.Message)"
    }
}

Start-Sleep -Seconds 8

$Args = @(
    "E:\Data\baidu\safety_project\scripts\train_yolo_fire_smoke.py",
    "--resume",
    "--batch", "4",
    "--imgsz", "416",
    "--low-mem"
)

Write-SwitchLog "starting_fast_resume batch=4 imgsz=416 low_mem=true amp=false"
Start-Process -FilePath "C:\Users\1\miniconda3\python.exe" `
    -ArgumentList $Args `
    -WorkingDirectory $RootDir `
    -WindowStyle Hidden `
    -RedirectStandardOutput $OutLog `
    -RedirectStandardError $ErrLog

Write-SwitchLog "started_fast_resume out=$OutLog err=$ErrLog"
