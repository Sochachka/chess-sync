# Chess Sync

Учебный проект по многопоточности и мониторингу процессов в Windows. Программа запускает 1000 партий между двумя ботами с упрощёнными правилами шахмат.

- Потоки ботов по очереди меняют состояние доски. Для синхронизации используются `std::mutex` и `std::condition_variable`.
- Именованный мьютекс Windows ограничивает запуск одним экземпляром. Критическая секция защищает очередь журнала.
- Программа записывает результаты в `chess_stats.txt`. Скрипт PowerShell снимает показатели CPU и памяти процесса и сохраняет их в `monitor_results.csv`.

## Сборка и запуск

В Developer PowerShell for Visual Studio 2022 выполните в папке проекта:

```powershell
cl.exe /nologo /EHsc /std:c++17 /source-charset:utf-8 /execution-charset:.1251 /O2 /FeSCHAHMATI.exe main.cpp
.\SCHAHMATI.exe
```

Для запуска с мониторингом выполните `./monitor.ps1`. При запуске симулятор предложит нажать Enter.
