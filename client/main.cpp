// ParticipantClient — ЛР №7, варіант 8 (ReserveDesk), Студент 2.
// Windows, Winsock 2, C++17.
//
//   client.exe --port 50707 --id A                  інтерактивний режим
//   client.exe --port 50707 --bench 5 [--no-pause]  навантажувальний тест Т7
//
// Збірка (Developer Command Prompt):
//   cl /std:c++17 /EHsc /O2 /utf-8 client.cpp

#ifdef _MSC_VER
#pragma execution_character_set("utf-8")
#pragma comment(lib, "Ws2_32.lib")
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <vector>

#include "Connection.h"
#include "client.h"
#include "benchmark.h"

// ------------------------------------------------------- інтерактивний режим

const char* HELP =
"Commands:\n"
"  reserve S1 15000   reserve a resource for ttl_ms\n"
"  cancel S1          cancel your active reservation\n"
"  status S1          check resource status\n"
"  list               list all resources\n"
"  probe [token]      verify client-server-JournalService chain\n"
"  quit               graceful disconnect\n"
"For testing:\n"
"  raw <OP> [args]    send arbitrary operation (T4), e.g.: raw FOO\n"
"  rawline <text>     send raw frame without validation (T4), e.g.: rawline abc\n"
"  kill               terminate immediately without QUIT (T5)\n"
"  help";

std::string describe(const std::string& code) {
    if (code == "BAD_REQUEST")  return "invalid frame format or argument";
    if (code == "UNKNOWN_OP")   return "unknown operation";
    if (code == "NOT_FOUND")    return "resource not found";
    if (code == "CONFLICT")     return "resource already reserved, already free, or owned by another client";
    if (code == "BAD_STATE")    return "operation not allowed in current session state";
    if (code == "DUPLICATE")    return "this client_id is already connected";
    if (code == "HELPER_ERROR") return "JournalService unavailable, operation not confirmed";
    if (code == "BUSY")         return "server is busy";
    return "";
}

std::string formatOkText(const std::string& raw) {
    const std::vector<std::string> f = split(raw, ';');
    if (f.empty()) return raw;

    if (f[0] == "RESERVED" && f.size() == 3) {
        return f[1] + " is RESERVED for " + f[2] + " ms";
    }
    if (f[0] == "FREE" && f.size() == 2) {
        return f[1] + " is now FREE (reservation cancelled)";
    }
    if (f.size() == 4 && (f[1] == "RESERVED" || f[1] == "FREE")) {
        if (f[1] == "FREE") return f[0] + " is FREE";
        return f[0] + " is RESERVED by " + f[2] + " (" + f[3] + " ms remaining)";
    }
    if (f.size() == 1 && raw.find(':') != std::string::npos) {
        std::ostringstream out;
        out << "Resources:";
        for (const std::string& item : split(raw, ',')) {
            const std::vector<std::string> p = split(item, ':');
            if (p.size() == 4) {
                out << "\n    " << p[0] << " -> " << p[1];
                if (p[1] == "RESERVED") {
                    out << " (owner: " << p[2] << ", " << p[3] << " ms left)";
                }
            }
            else {
                out << "\n    " << item;
            }
        }
        return out.str();
    }
    if (raw == "HELLO") return "Session registered (HELLO)";
    if (raw == "QUIT")  return "Session closed (QUIT)";

    return raw;
}

void show(const Reply& r) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(1);
    switch (r.status) {
    case Reply::Ok:
        out << "OK  " << formatOkText(r.text) << "   [" << r.rttMs << " ms]";
        break;
    case Reply::Error: {
        out << "ERR " << r.text;
        const std::string d = describe(r.text);
        if (!d.empty()) out << " - " << d;
        break;
    }
    case Reply::Timeout:
        out << "No reply within 10 s. OUTCOME UNKNOWN: request is not retried.\n"
            "Reconnect and verify resource state using 'status'.";
        break;
    case Reply::Disconnected:
        out << "Connection lost. OUTCOME UNKNOWN: request is not retried.";
        break;
    }
    say(out.str());
}

int runInteractive(unsigned short port, const std::string& id) {
    Connection conn(id, true);
    if (!conn.open(port)) return 1;

    const Reply hello = conn.request("HELLO");
    show(hello);
    if (hello.status != Reply::Ok) return 1;

    say("Client " + id + ", PID " + std::to_string(GetCurrentProcessId()) + "\n" + HELP);
    int probeNo = 0;

    while (conn.alive()) {
        {
            prompt(id + "> ");
        }
        std::string line;
        const bool eof = !std::getline(std::cin, line);
        if (!conn.alive()) break;
        if (eof) line = "quit";

        std::istringstream in(line);
        std::string cmd, word;
        std::vector<std::string> args;
        in >> cmd;
        while (in >> word) args.push_back(word);
        if (cmd.empty()) continue;

        if (cmd == "help") { say(HELP); continue; }
        if (cmd == "kill") {
            conn.journal().write(id, "-", "KILL", "exit without QUIT");
            ExitProcess(0);
        }
        if (cmd == "rawline") {
            const size_t pos = line.find("rawline");
            const size_t start = (pos != std::string::npos) ? pos + 7 : line.size();
            std::string payload = (start < line.size()) ? line.substr(start) : "";
            if (!payload.empty() && payload[0] == ' ') payload.erase(0, 1);
            show(conn.rawLine(payload));
            continue;
        }
        if (line.find(';') != std::string::npos) {
            say("Character ';' is not allowed in arguments.");
            continue;
        }
        if (cmd == "quit") {
            conn.expectClose();
            show(conn.request("QUIT"));
            break;
        }

        std::string tail;
        size_t need = 0;
        if (cmd == "reserve") { tail = "RESERVE"; need = 2; }
        else if (cmd == "cancel") { tail = "CANCEL";  need = 1; }
        else if (cmd == "status") { tail = "STATUS";  need = 1; }
        else if (cmd == "list") { tail = "LIST";    need = 0; }
        else if (cmd == "probe") {
            tail = "PROBE"; need = 1;
            if (args.empty()) args.push_back(id + "-" + std::to_string(++probeNo));
        }
        else if (cmd == "raw" && !args.empty()) {
            tail = args.front();
            args.erase(args.begin());
            need = args.size();
        }
        else { say("Unknown command, see 'help'."); continue; }

        if (args.size() != need) { say("Invalid number of arguments, see 'help'."); continue; }
        const std::string token = cmd == "probe" ? args[0] : "";
        for (const std::string& a : args) tail += ";" + a;

        const Reply r = conn.request(tail);
        show(r);
        if (!token.empty() && r.status == Reply::Ok && r.text != token)
            say("[WARN] Reply token does not match sent token!");
    }

    conn.close();
    return 0;
}

// ----------------------------------------------------------------------- main

int usage() {
    std::cout << "Usage:\n"
        "  client.exe --port 50707 --id A|B|C|L1..L10\n"
        "  client.exe --port 50707 --bench 1..10 [--no-pause]\n";
    return 1;
}

bool parseNumber(const std::string& s, int low, int high, int& value) {
    if (s.empty() || s.size() > 5 || s.find_first_not_of("0123456789") != std::string::npos)
        return false;
    value = std::stoi(s);
    return value >= low && value <= high;
}

int main(int argc, char* argv[]) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    int port = 50707, bench = 0;
    bool pause = true;
    std::string id;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--port" && i + 1 < argc) {
            if (!parseNumber(argv[++i], 1, 65535, port)) return usage();
        }
        else if (a == "--bench" && i + 1 < argc) {
            if (!parseNumber(argv[++i], 1, 10, bench)) return usage();
        }
        else if (a == "--id" && i + 1 < argc) {
            id = argv[++i];
        }
        else if (a == "--no-pause") {
            pause = false;
        }
        else {
            return usage();
        }
    }

    bool validId = id == "A" || id == "B" || id == "C";
    int load = 0;
    if (id.size() > 1 && id[0] == 'L') validId = parseNumber(id.substr(1), 1, 10, load);
    if ((bench == 0) == id.empty() || (bench == 0 && !validId)) return usage();

    WSADATA wsa{};
    const int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (rc != 0) {
        std::cout << "WSAStartup failed, error: " << rc << "\n";
        return 1;
    }

    const unsigned short p = static_cast<unsigned short>(port);
    const int code = bench ? runBench(p, bench, pause) : runInteractive(p, id);

    WSACleanup();
    return code;
}