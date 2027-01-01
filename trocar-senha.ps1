$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$rootDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$serverDir = Join-Path $rootDir "server"
$envPath = Join-Path $serverDir ".env"
$legacyKeyPath = Join-Path $serverDir "data\.api_key"

Write-Host "===============================================" -ForegroundColor Cyan
Write-Host "   Switch Reader - Definir / Trocar Senha Fixa" -ForegroundColor Cyan
Write-Host "===============================================" -ForegroundColor Cyan
Write-Host "A senha fica salva APENAS neste PC (server\.env) e nunca sobe para o GitHub."
Write-Host ""

do {
    $pwdPlain = (Read-Host "Digite sua nova senha fixa").Trim()
} while ($pwdPlain -eq "")

$content = "# Senha local fixa do Switch Reader (ignorado pelo Git)`r`nSENHA=$pwdPlain`r`nSWITCH_READER_PORT=8080`r`n"
[System.IO.File]::WriteAllText($envPath, $content, [System.Text.UTF8Encoding]::new($false))

if (Test-Path -LiteralPath $legacyKeyPath) {
    Remove-Item -LiteralPath $legacyKeyPath -Force -ErrorAction SilentlyContinue
}

Write-Host ""
Write-Host "Pronto! Sua nova senha fixa ja esta ativa." -ForegroundColor Green
Write-Host "(Como o servidor le server\.env em tempo real, nem precisa reiniciar se ele ja estiver aberto.)"
