# ReservationServer

## Build / run

MSVC (finds VS environment itself via vswhere, if cl is not in PATH):

    build.bat           (release)
    build.bat debug     (with .pdb)

or MinGW:

    g++ -std=c++17 -O2 -municode -o build/server.exe main.cpp server.cpp client_conn.cpp journal_conn.cpp util.cpp -lws2_32

Run:

    server [--port 50707] [--journal "journal.exe"] [--log server_log.csv]

`--journal` is a full command line, passed to CreateProcessW (e.g. `--journal "python -u fake_journal.py"`).
Ctrl+C - graceful stop (clients are disconnected, journal gets `END`).
Enter in server console - log `STATS cpu_ms=... ws_kb=...` (server CPU user+kernel since start, Working Set) for T7.

Resources: `S1`, `S2`, `S3` (fixed).

## Log

`server_log.csv`: `time;pid;role;client_id;ref;op;result` (also printed to stdout).
