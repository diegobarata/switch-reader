$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$rootDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$serverDir = Join-Path $rootDir "server"
$envPath = Join-Path $serverDir ".env"
$legacyKeyPath = Join-Path $serverDir "data\.api_key"
$uvicornExe = Join-Path $serverDir ".venv\Scripts\uvicorn.exe"

Write-Host "===============================================" -ForegroundColor Cyan
Write-Host "   Switch Reader - Servidor Local" -ForegroundColor Cyan
Write-Host "===============================================" -ForegroundColor Cyan

# 1. Verifica se ja existe uma SENHA configurada em server\.env
$hasPassword = $false
if (Test-Path -LiteralPath $envPath) {
    $lines = Get-Content -LiteralPath $envPath -Encoding UTF8
    foreach ($l in $lines) {
        if ($l -match "^\s*(SENHA|SWITCH_READER_PASSWORD|SWITCH_READER_API_KEY)\s*=\s*(.+)\s*$") {
            if ($Matches[2].Trim() -ne "" -and $Matches[2].Trim() -ne "coloque_sua_senha_aqui") {
                $hasPassword = $true
            }
        }
    }
}

if (-not $hasPassword) {
    Write-Host ""
    Write-Host "Configuracao inicial (feita apenas 1 vez):" -ForegroundColor Yellow
    Write-Host "Escolha uma senha fixa sua. Ela fica salva SOMENTE neste PC (server\.env)"
    Write-Host "e nunca e enviada para o GitHub."
    Write-Host ""
    do {
        $pwdPlain = (Read-Host "Digite a senha fixa que deseja usar").Trim()
    } while ($pwdPlain -eq "")

    $content = "# Senha local fixa do Switch Reader (ignorado pelo Git)`r`nSENHA=$pwdPlain`r`nSWITCH_READER_PORT=8080`r`n"
    [System.IO.File]::WriteAllText($envPath, $content, [System.Text.UTF8Encoding]::new($false))
    if (Test-Path -LiteralPath $legacyKeyPath) {
        Remove-Item -LiteralPath $legacyKeyPath -Force -ErrorAction SilentlyContinue
    }
    Write-Host "Senha salva com sucesso em server\.env!" -ForegroundColor Green
}

# 2. Remove arquivo legado .api_key para nunca haver conflito com a senha fixa do .env
if (Test-Path -LiteralPath $legacyKeyPath) {
    Remove-Item -LiteralPath $legacyKeyPath -Force -ErrorAction SilentlyContinue
}

# 3. Encerra qualquer processo uvicorn antigo preso na porta 8080
$staleConns = Get-NetTCPConnection -LocalPort 8080 -State Listen -ErrorAction SilentlyContinue
foreach ($c in $staleConns) {
    if ($c.OwningProcess -gt 0) {
        Write-Host "Encerrando processo antigo na porta 8080 (PID $($c.OwningProcess))..." -ForegroundColor DarkGray
        Stop-Process -Id $c.OwningProcess -Force -ErrorAction SilentlyContinue
    }
}

# 4. Detecta o IP local para mostrar o endereco exato do Switch
$lanIp = (Get-NetIPAddress -AddressFamily IPv4 |
    Where-Object { $_.IPAddress -notlike "127.*" -and $_.IPAddress -notlike "169.254.*" } |
    Select-Object -First 1 -ExpandProperty IPAddress)
if (-not $lanIp) { $lanIp = "127.0.0.1" }

Write-Host ""
Write-Host "-> Painel no PC     : http://localhost:8080/admin" -ForegroundColor Green
Write-Host "-> URL no Switch    : http://${lanIp}:8080" -ForegroundColor Green
Write-Host "-> Senha ativa      : a sua senha fixa de server\.env (para mudar, use trocar-senha.bat)" -ForegroundColor Yellow
Write-Host ""

Set-Location -LiteralPath $serverDir
& $uvicornExe app.main:app --host 0.0.0.0 --port 8080
