// journal.cpp — JournalService (Студент 3), ЛР №7, варіант 8 ReserveDesk
// ОС: Windows, C++17.
//
// Як це працює:
//   Сервер запускає journal.exe через CreatePipe + CreateProcessW (розділ 3.3–3.4).
//   Для нас це звичайні stdin/stdout:
//     std::cin  — читаємо команди від сервера (рядки, що закінчуються LF);
//     std::cout — відправляємо серверу відповіді (ACK / NAK);
//     std::cerr — лише діагностика, НЕ протокол (щоб не змішувати з відповідями).
//
// Протокол (сервер -> journal):
//   J;<seq>;<OP>;<resource>;<owner>;<ttl_ms>   OP: RESERVE | EXPIRE | CANCEL
//   PROBE;<seq>;<token>
//   END
// Відповіді (journal -> сервер):
//   ACK;<seq>              запис збережено у reservations.csv
//   ACK;<seq>;<token>      відповідь на PROBE
//   NAK;<seq>;<причина>    помилка (BAD_REQUEST, TOO_LONG, WRITE_FAILED)
//
// Завершення: команда END або EOF на stdin (сервер закрив свій кінець каналу).

#include <windows.h>
#include <io.h>      // _setmode, _fileno
#include <fcntl.h>   // _O_BINARY
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

static const size_t MAX_LINE = 512;   // обмеження з розділу 11 (запит до 512 байтів)

// Розбити рядок за роздільником ';'
static std::vector<std::string> split(const std::string& s, char delim) {
    std::vector<std::string> parts;
    std::string item;
    std::stringstream ss(s);
    while (std::getline(ss, item, delim)) parts.push_back(item);
    if (!s.empty() && s.back() == delim) parts.push_back("");  // порожнє останнє поле
    return parts;
}

// Поточний локальний час у вигляді "2026-12-10 14:03:05.123"
static std::string now_str() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    return buf;
}

// Надіслати серверу один рядок відповіді і ОДРАЗУ flush,
// інакше відповідь може залишитися в буфері і сервер чекатиме вічно.
static void reply(const std::string& msg) {
    std::cout << msg << '\n';
    std::cout.flush();
}

// Власний журнал процесу у спільному форматі команди:
// час;PID;роль;client_id;request_id;операція;результат
static std::ofstream g_log;
static void log_op(const std::string& owner, const std::string& seq,
    const std::string& op, const std::string& result) {
    if (!g_log.is_open()) return;
    g_log << now_str() << ';' << GetCurrentProcessId() << ";JOURNAL;"
        << owner << ';' << seq << ';' << op << ';' << result << '\n';
    g_log.flush();
}

int main() {
    // У Windows stdin/stdout за замовчуванням у текстовому режимі: '\n' перетворюється на "\r\n".
    // Двійковий режим — щоб сервер отримував рівно те, що ми пишемо (рядок + LF).
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    DWORD pid = GetCurrentProcessId();
    std::cerr << "[journal] started, PID=" << pid << std::endl;

    // Файл результатів варіанта. Режим app — дописуємо в кінець, нічого не затираємо.
    // Чи файл новий або порожній? Перевіряємо ДО відкриття на запис:
    // у режимі app tellp() одразу після відкриття завжди 0, тому на ньому не можна покладатися.
    bool is_new;
    {
        std::ifstream check("reservations.csv");
        is_new = !check.good() || check.peek() == EOF;
    }
    std::ofstream csv("reservations.csv", std::ios::app);
    if (csv.is_open() && is_new)
        csv << "time;seq;op;resource;owner;ttl_ms\n";   // заголовок лише для нового файлу
    if (!csv.is_open())
        std::cerr << "[journal] ERROR: cannot open reservations.csv" << std::endl;

    g_log.open("journal_helper.csv", std::ios::app);

    std::string line;
    while (std::getline(std::cin, line)) {          // getline повертає false при EOF
        if (!line.empty() && line.back() == '\r')   // якщо сервер прислав CRLF — прибрати CR
            line.pop_back();
        if (line.empty()) continue;

        if (line.size() > MAX_LINE) {
            reply("NAK;0;TOO_LONG");
            log_op("-", "0", "?", "TOO_LONG");
            continue;
        }

        std::vector<std::string> p = split(line, ';');
        const std::string& cmd = p[0];

        // ---- END: сервер просить завершитися ----
        if (cmd == "END") {
            log_op("-", "-", "END", "OK");
            break;
        }

        // ---- PROBE;seq;token: перевірка зв'язку, нічого не пишемо у reservations.csv ----
        if (cmd == "PROBE") {
            if (p.size() != 3) { reply("NAK;0;BAD_REQUEST"); continue; }
            reply("ACK;" + p[1] + ";" + p[2]);
            continue;   // PROBE не журналюємо — їх 50×N у тесті T7
        }

        // ---- J;seq;OP;resource;owner;ttl_ms: записати перехід стану ----
        if (cmd == "J") {
            if (p.size() != 6) { reply("NAK;0;BAD_REQUEST"); continue; }
            const std::string& seq = p[1];
            const std::string& op = p[2];
            if (op != "RESERVE" && op != "EXPIRE" && op != "CANCEL") {
                reply("NAK;" + seq + ";BAD_REQUEST");
                log_op(p[4], seq, op, "BAD_REQUEST");
                continue;
            }

            bool ok = false;
            if (csv.is_open()) {
                csv << now_str() << ';' << seq << ';' << op << ';'
                    << p[3] << ';' << p[4] << ';' << p[5] << '\n';
                csv.flush();              // спершу реально зберегти на диск...
                ok = csv.good();
            }

            if (ok) {
                reply("ACK;" + seq);      // ...і лише тоді підтвердити серверу
                log_op(p[4], seq, op, "ACK");
            }
            else {
                reply("NAK;" + seq + ";WRITE_FAILED");
                log_op(p[4], seq, op, "WRITE_FAILED");
            }
            continue;
        }

        // ---- Невідома команда ----
        reply("NAK;0;BAD_REQUEST");
        log_op("-", "-", cmd, "BAD_REQUEST");
    }

    // Сюди потрапляємо після END або EOF (сервер закрив канал).
    std::cerr << "[journal] exiting, PID=" << pid << std::endl;
    csv.close();
    g_log.close();
    return 0;
}
