#define NOMINMAX

#include <iostream>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <random>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <string>
#include <sstream>
#include <atomic>
#include <cctype>
#include <ctime>
#include <cstdlib>
#include <deque>
#include <thread>
#include <windows.h>
#include <process.h>
#include <psapi.h>

#pragma comment(lib, "psapi.lib")

using namespace std;

// WINDOWS API

HANDLE single_instance_mutex = NULL;

// КОНФИГУРАЦИЯ

const int BOARD_SIZE = 8;
const int GAMES_COUNT = 1000;
const int MAX_MOVES = 400;

// СОСТОЯНИЕ ИГРЫ

// СИНХРОНИЗАЦИЯ ПОТОКОВ
// Мьютекс защищает шахматную доску от одновременного изменения двумя ботами.

mutex board_mutex;

// Условная переменная нужна для организации очередности ходов.
// Один бот ожидает, пока другой закончит свой ход.

condition_variable turn_cv;

char board[BOARD_SIZE][BOARD_SIZE];

int current_turn = 1;

bool white_king_alive = true;
bool black_king_alive = true;
bool game_over = false;

int moves_in_game = 0;

atomic<int> global_moves(0);

// ОЧЕРЕДЬ ЛОГОВ

// КРИТИЧЕСКАЯ СЕКЦИЯ 
// Защищает очередь логов от одновременного изменения потоками.

CRITICAL_SECTION log_queue_cs;

deque<string> log_queue;

// СТАТИСТИКА

mutex stats_mutex;

long long total_cpu_white_ns = 0;
long long total_cpu_black_ns = 0;

long long total_wall_white_ns = 0;
long long total_wall_black_ns = 0;

long long total_moves_white = 0;
long long total_moves_black = 0;

long long total_caps_white = 0;
long long total_caps_black = 0;

int wins_white = 0;
int wins_black = 0;
int draws = 0;

// ГЕНЕРАТОР СЛУЧАЙНЫХ ЧИСЕЛ

thread_local mt19937 tls_rng(
    random_device{}() ^
    (unsigned)hash<thread::id>{}(this_thread::get_id())
);

int get_random(int max_val)
{
    if (max_val <= 0) return 0;

    uniform_int_distribution<int> dist(0, max_val - 1);

    return dist(tls_rng);
}

// ЗНАЧЕНИЯ ШАХМАТНЫХ ФИГУР

int get_piece_value(char p)
{
    switch (tolower((unsigned char)p))
    {
    case 'k': return 10000;
    case 'q': return 900;
    case 'r': return 500;
    case 'b': return 300;
    case 'n': return 300;
    case 'p': return 100;
    default: return 0;
    }
}

// ИНИЦИАЛИЗАЦИЯ ДОСКИ

void init_board()
{
    static const char* setup[BOARD_SIZE] =
    {
        "rnbqkbnr",
        "pppppppp",
        "        ",
        "        ",
        "        ",
        "        ",
        "PPPPPPPP",
        "RNBQKBNR"
    };

    for (int i = 0; i < BOARD_SIZE; i++)
        for (int j = 0; j < BOARD_SIZE; j++)
            board[i][j] = setup[i][j];

    white_king_alive = true;
    black_king_alive = true;
    game_over = false;
    current_turn = 1;
    moves_in_game = 0;
}

// ПРОВЕРКА СВОБОДНОГО ПУТИ

bool is_path_clear(int r1, int c1, int r2, int c2)
{
    int dr = (r2 > r1) ? 1 : ((r2 < r1) ? -1 : 0);
    int dc = (c2 > c1) ? 1 : ((c2 < c1) ? -1 : 0);

    int r = r1 + dr;
    int c = c1 + dc;

    while (r != r2 || c != c2)
    {
        if (board[r][c] != ' ')
            return false;

        r += dr;
        c += dc;
    }

    return true;
}

// ПРОВЕРКА ДОПУСТИМОСТИ ХОДА

bool is_valid_move(int r1, int c1, int r2, int c2, int player)
{
    if (r1 < 0 || r1 >= BOARD_SIZE ||
        c1 < 0 || c1 >= BOARD_SIZE)
        return false;

    if (r2 < 0 || r2 >= BOARD_SIZE ||
        c2 < 0 || c2 >= BOARD_SIZE)
        return false;

    if (r1 == r2 && c1 == c2)
        return false;

    char p = board[r1][c1];

    if (p == ' ')
        return false;

    if (player == 1 && !isupper((unsigned char)p))
        return false;

    if (player == 2 && !islower((unsigned char)p))
        return false;

    int dr = abs(r1 - r2);
    int dc = abs(c1 - c2);

    char type = (char)tolower((unsigned char)p);
    char target = board[r2][c2];

    if (player == 1 && target != ' ' &&
        isupper((unsigned char)target))
        return false;

    if (player == 2 && target != ' ' &&
        islower((unsigned char)target))
        return false;

    if (type == 'p')
    {
        int dir = (player == 1) ? -1 : 1;

        if (c1 == c2 && r2 == r1 + dir &&
            target == ' ')
            return true;

        if (c1 == c2 && r2 == r1 + 2 * dir &&
            target == ' ')
        {
            int start_row = (player == 1) ? 6 : 1;

            if (r1 == start_row &&
                board[r1 + dir][c1] == ' ')
                return true;
        }

        if (dc == 1 && r2 == r1 + dir &&
            target != ' ')
            return true;

        return false;
    }

    if (type == 'n')
        return (dr == 2 && dc == 1) ||
        (dr == 1 && dc == 2);

    if (type == 'b')
        return (dr == dc) &&
        is_path_clear(r1, c1, r2, c2);

    if (type == 'r')
        return ((dr == 0 || dc == 0) && dr + dc > 0) &&
        is_path_clear(r1, c1, r2, c2);

    if (type == 'q')
        return (dr == dc || dr == 0 || dc == 0) &&
        is_path_clear(r1, c1, r2, c2);

    if (type == 'k')
        return dr <= 1 && dc <= 1;

    return false;
}

// ПРОВЕРКА АТАКИ НА КЛЕТКУ

bool is_square_attacked(int r, int c, int player)
{
    int enemy = (player == 1) ? 2 : 1;

    for (int i = 0; i < BOARD_SIZE; i++)
    {
        for (int j = 0; j < BOARD_SIZE; j++)
        {
            char ep = board[i][j];

            if (ep == ' ')
                continue;

            if (enemy == 1 && !isupper((unsigned char)ep))
                continue;

            if (enemy == 2 && !islower((unsigned char)ep))
                continue;

            char saved = board[r][c];

            board[r][c] = (enemy == 1) ? 'P' : 'p';

            bool attacked = is_valid_move(i, j, r, c, enemy);

            board[r][c] = saved;

            if (attacked)
                return true;
        }
    }

    return false;
}

// ИСКУССТВЕННЫЙ ИНТЕЛЛЕКТ

pair<pair<int, int>, pair<int, int>>
get_smart_move(int player)
{
    struct Move
    {
        int r1, c1, r2, c2, score;
    };

    vector<Move> moves;

    for (int r1 = 0; r1 < BOARD_SIZE; r1++)
    {
        for (int c1 = 0; c1 < BOARD_SIZE; c1++)
        {
            char p = board[r1][c1];

            if (p == ' ')
                continue;

            if (player == 1 && !isupper((unsigned char)p))
                continue;

            if (player == 2 && !islower((unsigned char)p))
                continue;

            for (int r2 = 0; r2 < BOARD_SIZE; r2++)
            {
                for (int c2 = 0; c2 < BOARD_SIZE; c2++)
                {
                    if (!is_valid_move(r1, c1, r2, c2, player))
                        continue;

                    char target = board[r2][c2];

                    board[r2][c2] = p;
                    board[r1][c1] = ' ';

                    int score = 0;

                    int valTarget = get_piece_value(target);
                    int valMover = get_piece_value(p);

                    if (target != ' ')
                        score += valTarget * 10;

                    int king_r = -1;
                    int king_c = -1;

                    for (int i = 0; i < BOARD_SIZE; i++)
                    {
                        for (int j = 0; j < BOARD_SIZE; j++)
                        {
                            char k = board[i][j];

                            if (player == 1 && k == 'K')
                            {
                                king_r = i;
                                king_c = j;
                            }

                            if (player == 2 && k == 'k')
                            {
                                king_r = i;
                                king_c = j;
                            }
                        }
                    }

                    if (king_r != -1 &&
                        is_square_attacked(king_r, king_c, player))
                    {
                        score -= 100000;
                    }
                    else if (is_square_attacked(r2, c2, player))
                    {
                        score -= valMover * 5;
                    }

                    board[r1][c1] = p;
                    board[r2][c2] = target;

                    if (score > -50000)
                    {
                        moves.push_back(
                            { r1, c1, r2, c2, score }
                        );
                    }
                }
            }
        }
    }

    if (moves.empty())
        return { {-1, -1}, {-1, -1} };

    int max_score = -999999;

    vector<Move> best_moves;

    for (const auto& m : moves)
    {
        if (m.score > max_score)
        {
            max_score = m.score;
            best_moves.clear();
            best_moves.push_back(m);
        }
        else if (m.score == max_score)
        {
            best_moves.push_back(m);
        }
    }

    Move chosen = best_moves[get_random((int)best_moves.size())];

    return {
        {chosen.r1, chosen.c1},
        {chosen.r2, chosen.c2}
    };
}

// ЗАПИСЬ ЛОГОВ

void push_log(const string& s)
{
    // ВХОД В КРИТИЧЕСКУЮ СЕКЦИЮ WINDOWS API
    // Только один поток может изменять очередь логов.

    EnterCriticalSection(&log_queue_cs);

    log_queue.push_back(s);

    // ВЫХОД ИЗ КРИТИЧЕСКОЙ СЕКЦИИ
    // Освобождаем доступ к очереди для других потоков.

    LeaveCriticalSection(&log_queue_cs);
}

// ВЫПОЛНЕНИЕ ХОДА

bool make_move(int player, long long& my_caps)
{
    auto move = get_smart_move(player);

    if (move.first.first == -1)
    {
        if (player == 1)
            white_king_alive = false;
        else
            black_king_alive = false;

        game_over = true;

        ostringstream os;

        os << (player == 1 ? "W: " : "B: ")
            << "NO MOVES -> LOSE\n";

        push_log(os.str());

        turn_cv.notify_all();

        return true;
    }

    int r1 = move.first.first;
    int c1 = move.first.second;

    int r2 = move.second.first;
    int c2 = move.second.second;

    char p = board[r1][c1];
    char target = board[r2][c2];

    if (target != ' ')
    {
        if (player == 1)
        {
            total_caps_white++;
            my_caps++;
        }
        else
        {
            total_caps_black++;
            my_caps++;
        }
    }

    {
        ostringstream os;

        os << (player == 1 ? "W: " : "B: ")
            << p << " ["
            << r1 << "," << c1 << "]->["
            << r2 << "," << c2 << "]";

        if (target != ' ')
            os << " (x" << target << ")";

        os << "\n";

        push_log(os.str());
    }

    if (target != ' ' &&
        tolower((unsigned char)target) == 'k')
    {
        if (player == 1)
            black_king_alive = false;
        else
            white_king_alive = false;

        game_over = true;
    }

    board[r2][c2] = p;
    board[r1][c1] = ' ';

    global_moves++;
    moves_in_game++;

    if (moves_in_game >= MAX_MOVES)
        game_over = true;

    current_turn = (player == 1) ? 2 : 1; //это пробуждает ожидающий поток, чтобы передать ход другому боту(либо всех если игра завершилась)

    // СИНХРОНИЗАЦИЯ:
    // Если игра завершена, пробуждаем все ожидающие потоки.
    // Если игра продолжается, пробуждаем поток следующего бота.

    if (game_over)
        turn_cv.notify_all();
    else
        turn_cv.notify_one(); // по это

    return true;
}

// РЕЗУЛЬТАТЫ БОТА

struct BotResult
{
    long long moves = 0;
    long long captures = 0;
    long long cpu_ns = 0;
    long long wall_ns = 0;
};

// ПОТОК БОТА

void bot_func(int player, BotResult& res)
{
    auto wall_start = chrono::high_resolution_clock::now();

    clock_t cpu_start = clock();

    while (true)
    {
        // КРИТИЧЕСКАЯ СЕКЦИЯ:

        unique_lock<mutex> lock(board_mutex); //это не выполняет ход одновременно с другим ботом

        // СИНХРОНИЗАЦИЯ ПОТОКОВ:
        // Бот ожидает своей очереди.
        // Во время ожидания wait временно освобождает мьютекс,
        // а после пробуждения снова захватывает его.

        turn_cv.wait(lock, [&]
            {
                return game_over || current_turn == player;
            }); // по это

        if (game_over)
            break;

        long long caps = 0;

        make_move(player, caps);

        res.moves++;
        res.captures += caps;

        if (game_over)
            break;
    }

    auto wall_end = chrono::high_resolution_clock::now();

    clock_t cpu_end = clock();

    res.wall_ns =
        chrono::duration_cast<chrono::nanoseconds>(
            wall_end - wall_start
        ).count();

    res.cpu_ns =
        (long long)((double)(cpu_end - cpu_start) /
            CLOCKS_PER_SEC * 1e9);
}

// ДАННЫЕ ДЛЯ ПОТОКОВ

struct BotThreadArgs
{
    int player;
    BotResult* result;
};

// ОБЫЧНЫЙ ПОТОК БОТА ДЛЯ _beginthreadex

unsigned __stdcall bot_thread_proc(void* param)
{
    BotThreadArgs* args = (BotThreadArgs*)param;

    bot_func(args->player, *args->result);

    return 0;
}

// CREATE THREAD (КРЕАТ ТРЕД)
// ТОЧКА ВХОДА БЕЛОГО БОТА ЧЕРЕЗ WINAPI

DWORD WINAPI white_bot_thread_proc(LPVOID param)
{
    BotThreadArgs* args = (BotThreadArgs*)param;

    bot_func(args->player, *args->result);

    return 0;
}

// ПОТОК АРБИТРА

void referee_func()
{
    ofstream log("chess_stats.txt");

    if (log.is_open())
        log << "ПОЛНЫЕ ЛОГИ ВСЕХ "
        << GAMES_COUNT << " ИГР\n\n";

    for (int g = 0; g < GAMES_COUNT; g++)
    {
        {
            lock_guard<mutex> lk(board_mutex);

            init_board();
        }

        BotResult rw, rb;

        BotThreadArgs white_args = { 1, &rw };
        BotThreadArgs black_args = { 2, &rb };

        // креадфрэд
        // СОЗДАНИЕ ПОТОКА БЕЛОГО БОТА

        HANDLE white_thread = CreateThread(
            NULL,
            0,
            white_bot_thread_proc,
            &white_args,
            0,
            NULL
        );

        // СОЗДАНИЕ ПОТОКА ЧЕРНОГО БОТА

        HANDLE black_thread = (HANDLE)_beginthreadex(
            NULL,
            0,
            bot_thread_proc,
            &black_args,
            0,
            NULL
        );

        // ПРОВЕРКА СОЗДАНИЯ ПОТОКОВ

        if (white_thread == NULL || black_thread == NULL)
        {
            {
                lock_guard<mutex> lock(board_mutex);
                game_over = true;
            }

            turn_cv.notify_all(); //это арбитр ждёт пока те доиграют

            if (white_thread != NULL)
            {
                WaitForSingleObject(white_thread, INFINITE);
                CloseHandle(white_thread);
            }

            if (black_thread != NULL)
            {
                WaitForSingleObject(black_thread, INFINITE);
                CloseHandle(black_thread);
            }

            cout << "Ошибка создания потоков Windows!" << endl;

            if (log.is_open())
                log.close();

            return;
        }

        // ОЖИДАНИЕ ЗАВЕРШЕНИЯ ПОТОКОВ

        WaitForSingleObject(white_thread, INFINITE);
        WaitForSingleObject(black_thread, INFINITE);

        // ЗАКРЫТИЕ ДЕСКРИПТОРОВ

        CloseHandle(white_thread);
        CloseHandle(black_thread);

        // ЗАПИСЬ ЛОГОВ

        {
            // ВХОД В КРИТИЧЕСКУЮ СЕКЦИЮ WINDOWS API
            // Арбитр получает исключительный доступ к очереди логов.
            // Другие потоки не могут одновременно изменять очередь.

            EnterCriticalSection(&log_queue_cs);

            if (log.is_open())
            {
                log << "\nИГРА " << (g + 1) << "\n";

                for (auto& s : log_queue)
                    log << s;
            }

            log_queue.clear();

            // ВЫХОД ИЗ КРИТИЧЕСКОЙ СЕКЦИИ WINDOWS API

            LeaveCriticalSection(&log_queue_cs);
        }

        // СБОР СТАТИСТИКИ

        {
            lock_guard<mutex> st(stats_mutex);

            total_moves_white += rw.moves;
            total_moves_black += rb.moves;

            total_cpu_white_ns += rw.cpu_ns;
            total_cpu_black_ns += rb.cpu_ns;

            total_wall_white_ns += rw.wall_ns;
            total_wall_black_ns += rb.wall_ns;

            if (!black_king_alive && white_king_alive)
                wins_white++;
            else if (!white_king_alive && black_king_alive)
                wins_black++;
            else
                draws++;
        }
    }

    // ИТОГОВАЯ СТАТИСТИКА В ФАЙЛЕ

    if (log.is_open())
    {
        log << "\n\nИТОГОВАЯ СТАТИСТИКА ПО "
            << GAMES_COUNT << " ИГРАМ\n";

        log << "Побед белых: " << wins_white << "\n";
        log << "Побед черных: " << wins_black << "\n";
        log << "Ничьих: " << draws << "\n";

        log << "Всего ходов белых: "
            << total_moves_white << "\n";

        log << "Всего ходов черных: "
            << total_moves_black << "\n";

        log << "Съедено фигур белыми: "
            << total_caps_white << "\n";

        log << "Съедено фигур черными: "
            << total_caps_black << "\n";

        log.close();
    }
}

// WINDOWS API: ПОТОК АРБИТРА

unsigned __stdcall referee_thread_proc(void* param)
{
    referee_func();

    return 0;
}

// ГЛАВНАЯ ФУНКЦИЯ

int main()
{
    setlocale(LC_ALL, "Russian");

    // СОЗДАНИЕ СИСТЕМНОГО МЬЮТЕКСА WINDOWS

    single_instance_mutex = CreateMutexW(
        NULL,
        TRUE,
        L"Local\\ChessSyncLabMutex"
    ); // это не позволяет одновременно запустить несколько экземпляров программы с таким же именем мьютекса

    if (single_instance_mutex == NULL)
    {
        cout << "Ошибка создания системного мьютекса Windows.\n";
        return 1;
    }

    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        cout << "Программа SCHAHMATI уже запущена.\n";

        CloseHandle(single_instance_mutex);

        return 0;
    }

    cout << "Системный мьютекс Windows создан.\n";

    // ИНИЦИАЛИЗАЦИЯ КРИТИЧЕСКОЙ СЕКЦИИ WINDOWS API

    // InitializeCriticalSection подготавливает критическую секцию.
    // После этого потоки могут использовать EnterCriticalSection
    // и LeaveCriticalSection для защиты очереди логов.

    InitializeCriticalSection(&log_queue_cs);

    cout << "Критическая секция Windows API создана.\n";

    cout << "Запуск " << GAMES_COUNT
        << " партий. Умные боты\n";

    cout << "Нажмите Enter чтобы начать\n";

    cin.get();

    auto prog_start = chrono::high_resolution_clock::now();

    // СОЗДАНИЕ ПОТОКА АРБИТРА ЧЕРЕЗ _beginthreadex

    HANDLE referee_thread = (HANDLE)_beginthreadex(
        NULL,
        0,
        referee_thread_proc,
        NULL,
        0,
        NULL
    );

    if (referee_thread == NULL)
    {
        cout << "Ошибка создания потока арбитра!\n";

        // УДАЛЕНИЕ КРИТИЧЕСКОЙ СЕКЦИИ

        DeleteCriticalSection(&log_queue_cs);

        ReleaseMutex(single_instance_mutex);
        CloseHandle(single_instance_mutex);

        return 1;
    }

    // ОЖИДАНИЕ ЗАВЕРШЕНИЯ ПОТОКА АРБИТРА

    WaitForSingleObject(referee_thread, INFINITE);

    // ЗАКРЫТИЕ ДЕСКРИПТОРА

    CloseHandle(referee_thread);

    auto prog_end = chrono::high_resolution_clock::now();

    double real_time =
        chrono::duration<double>(
            prog_end - prog_start
        ).count();

    // ПОЛУЧЕНИЕ ИНФОРМАЦИИ О ПАМЯТИ WINDOWS

    PROCESS_MEMORY_COUNTERS pmc = {};

    SIZE_T peak_ram = 0;

    if (GetProcessMemoryInfo(
        GetCurrentProcess(),
        &pmc,
        sizeof(pmc)))
    {
        peak_ram = pmc.PeakWorkingSetSize / 1024;
    }

    system("cls");

    cout << "Симуляция " << GAMES_COUNT
        << " партий завершена\n\n";

    cout << "ОБЩАЯ СТАТИСТИКА\n";

    cout << "Побед Белых: " << wins_white << " "
        << fixed << setprecision(1)
        << (float)wins_white / GAMES_COUNT * 100
        << " процентов\n";

    cout << "Побед Черных: " << wins_black << " "
        << (float)wins_black / GAMES_COUNT * 100
        << " процентов\n";

    cout << "Ничьих: " << draws << "\n";

    cout << "Всего ходов Белые: "
        << total_moves_white << "\n";

    cout << "Всего ходов Черные: "
        << total_moves_black << "\n";

    cout << "Съедено фигур Белые: "
        << total_caps_white << "\n";

    cout << "Съедено фигур Черные: "
        << total_caps_black << "\n\n";

    cout << "ПОТОК 1 БЕЛЫЕ\n";

    cout << "CPU: " << fixed << setprecision(4)
        << total_cpu_white_ns / 1e9 << " сек\n";

    cout << "Wall: "
        << total_wall_white_ns / 1e9 << " сек\n";

    cout << "Эффективность: "
        << (total_moves_white > 0
            ? (float)total_caps_white /
            total_moves_white * 100 : 0)
        << " процентов\n\n";

    cout << "ПОТОК 2 ЧЕРНЫЕ\n";

    cout << "CPU: " << fixed << setprecision(4)
        << total_cpu_black_ns / 1e9 << " сек\n";

    cout << "Wall: "
        << total_wall_black_ns / 1e9 << " сек\n";

    cout << "Эффективность: "
        << (total_moves_black > 0
            ? (float)total_caps_black /
            total_moves_black * 100 : 0)
        << " процентов\n\n";

    cout << "СИСТЕМА\n";

    cout << "Реальное время: "
        << fixed << setprecision(3)
        << real_time << " сек\n";

    cout << "Пиковое RAM: "
        << peak_ram << " КБ\n";

    cout << "\nЛоги и статистика: chess_stats.txt\n";

    cout << "Нажмите Enter для выхода\n";

    cin.get();


    // DeleteCriticalSection освобождает ресурсы критической секции.
    // Вызывается после завершения всех рабочих потоков.

    DeleteCriticalSection(&log_queue_cs);

    // ОСВОБОЖДЕНИЕ СИСТЕМНОГО МЬЮТЕКСА WINDOWS

    ReleaseMutex(single_instance_mutex);

    CloseHandle(single_instance_mutex);

    single_instance_mutex = NULL;

    return 0;
}

