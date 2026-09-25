param(
    [ValidateSet('gateway','web','cloud')][string]$Mode='gateway',
    [ValidateSet('127.0.0.1','0.0.0.0')][string]$BindAddress='127.0.0.1',
    [ValidateRange(1,65535)][int]$Port=8000
)
$ErrorActionPreference='Stop'
if (!$PSBoundParameters.ContainsKey('Port')) {
    $Port=switch ($Mode) { 'gateway' {8000} 'web' {5173} 'cloud' {3000} }
}
$projectRoot=(Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
if ($Mode -eq 'gateway') {
    $gatewayPython=Join-Path $projectRoot 'gateway\.venv\Scripts\python.exe'
    if (!(Test-Path -LiteralPath $gatewayPython)) {
        throw 'Create the gateway environment first: python -m venv gateway/.venv; gateway/.venv/Scripts/python.exe -m pip install -r gateway/requirements.txt'
    }
    $env:LABGUARDIAN_GATEWAY_PORT=[string]$Port
    $env:LABGUARDIAN_DATA_DIR=Join-Path $projectRoot '.local\gateway\data'
    $env:LABGUARDIAN_REPORT_DIR=Join-Path $projectRoot '.local\gateway\reports'
    $env:LABGUARDIAN_KNOWLEDGE_DIR=Join-Path $projectRoot 'sdcard_pack\LG\KB'
    $env:LABGUARDIAN_WEB_DIR=Join-Path $projectRoot 'web_console\dist'
    & $gatewayPython -m uvicorn app:app --app-dir (Join-Path $projectRoot 'gateway') --host $BindAddress --port $Port --no-proxy-headers
} else {
    $webDirectory=Join-Path $projectRoot $(if($Mode -eq 'cloud'){'web_console_public'}else{'web_console'})
    Push-Location -LiteralPath $webDirectory
    try {
        $npmCommand=(Get-Command npm.cmd -ErrorAction Stop).Source
        if($Mode -eq 'cloud') { & $npmCommand run dev -- --host $BindAddress --port $Port }
        else { & $npmCommand run dev -- --host $BindAddress --port $Port }
    } finally { Pop-Location }
}
if($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
