# CHESS SYNC: ЗАПУСК И МОНИТОРИНГ ПРОЦЕССА WINDOWS

$ErrorActionPreference = 'Stop'
$projectPath = $PSScriptRoot

Write-Host '========================================'
Write-Host '       CHESS SYNC MONITOR'
Write-Host '========================================'
Write-Host ''

# Стандартные папки, в которые Visual Studio помещает EXE.
$possiblePaths = @(
    (Join-Path $projectPath 'SCHAHMATI.exe'),
    (Join-Path $projectPath 'Debug\SCHAHMATI.exe'),
    (Join-Path $projectPath 'Release\SCHAHMATI.exe'),
    (Join-Path $projectPath 'x64\Debug\SCHAHMATI.exe'),
    (Join-Path $projectPath 'x64\Release\SCHAHMATI.exe')
)

$exe = $possiblePaths | Where-Object { Test-Path $_ } | Select-Object -First 1

# Если EXE лежит в другой папке, ищем его внутри папки проекта.
if (-not $exe) {
    $found = Get-ChildItem -Path $projectPath -Filter 'SCHAHMATI.exe' -File -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($found) { $exe = $found.FullName }
}

if (-not $exe) {
    Write-Host 'ОШИБКА: SCHAHMATI.exe не найден.' -ForegroundColor Red
    Write-Host 'Сначала соберите проект в Visual Studio (Сборка -> Собрать решение).'
    Read-Host 'Нажмите Enter для выхода'
    exit 1
}

$exeDirectory = Split-Path -Parent $exe
$csvPath = Join-Path $projectPath 'monitor_results.csv'
$results = [System.Collections.Generic.List[object]]::new()

Write-Host "Найден файл: $exe"
Write-Host 'Запускаю шахматную программу...'
Write-Host ''

# Запускаем приложение в том же окне, чтобы можно было нажать Enter,
# когда сама C++ программа попросит начать симуляцию.
$process = Start-Process -FilePath $exe -WorkingDirectory $exeDirectory -PassThru -NoNewWindow
Write-Host "Процесс запущен. PID: $($process.Id)"
Write-Host 'Для начала симуляции следуйте приглашению C++ программы.'
Write-Host ''

while ($true) {
    try {
        $current = Get-Process -Id $process.Id -ErrorAction Stop
    }
    catch {
        break
    }

    $memoryMB = [math]::Round($current.WorkingSet64 / 1MB, 2)
    $cpuSeconds = if ($null -ne $current.CPU) { [math]::Round($current.CPU, 2) } else { 0 }
    $time = Get-Date -Format 'HH:mm:ss'

    $results.Add([PSCustomObject]@{
        Time = $time
        ProcessID = $process.Id
        MemoryMB = $memoryMB
        CPUSeconds = $cpuSeconds
    })

    Write-Host "[$time] PID=$($process.Id) | RAM=$memoryMB MB | CPU=$cpuSeconds сек"
    Start-Sleep -Seconds 1
}

$process.WaitForExit()

if ($results.Count -gt 0) {
    $results | Export-Csv -Path $csvPath -NoTypeInformation -Encoding UTF8
}
else {
    'Time,ProcessID,MemoryMB,CPUSeconds' | Set-Content -Path $csvPath -Encoding UTF8
}

Write-Host ''
Write-Host '========================================'
Write-Host '       МОНИТОРИНГ ЗАВЕРШЕН'
Write-Host '========================================'
Write-Host "Код завершения программы: $($process.ExitCode)"
Write-Host "Количество измерений: $($results.Count)"
Write-Host "CSV с результатами: $csvPath"
Read-Host 'Нажмите Enter для закрытия окна'
