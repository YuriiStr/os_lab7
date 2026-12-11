# ReservationServer

## Build / run

MSVC (finds VS environment itself via vswhere, if cl is not in PATH):

    build.bat           (release)
    build.bat debug     (with .pdb)

VS Code: Ctrl+Shift+B - debug build; F5 - build and run under debugger
(asks for journal command line; runs in external console so Ctrl+C works).

or MinGW:

    g++ -std=c++17 -O2 -municode -o build/server.exe main.cpp server.cpp client_if.cpp journal_if.cpp util.cpp -lws2_32

Run:

    server [--port 50707] [--journal "journal.exe"] [--log server_log.csv]

`--journal` is a full command line, passed to CreateProcessW (e.g. `--journal "python -u fake_journal.py"`).
Ctrl+C - graceful stop (clients are disconnected, journal gets `END`).

Resources: `S1`, `S2`, `S3` (fixed).

## Client protocol (TCP 127.0.0.1, ASCII, `;` separated, LF terminated)

    REQ;<request_id>;<client_id>;<OP>;<arg1>;...
    RES;<request_id>;OK;<data>...
    RES;<request_id>;ERR;<code>
    EVT;<type>;<data>...

- request_id - positive integer, echoed back in RES (not checked for uniqueness).
- Request max 512 bytes incl. LF; longer -> `RES;0;ERR;BAD_REQUEST` and disconnect.
- Unparseable line -> `RES;0;ERR;BAD_REQUEST`.
- One outstanding request per connection; EVT may come at any moment.
- More than 16 simultaneous connections -> `RES;0;ERR;BUSY` and disconnect.

| Request | OK response | Errors |
|---|---|---|
| `HELLO` (client_id = A, B, L1, ...; alnum, up to 16) | `OK;HELLO` | DUPLICATE (id in use), BAD_STATE (second HELLO), BAD_REQUEST |
| `PROBE;token` | `OK;token` | HELPER_ERROR |
| `RESERVE;res;ttl_ms` (3000..30000) | `OK;RESERVED;res;ttl_ms` | NOT_FOUND, CONFLICT (already reserved), BAD_REQUEST, HELPER_ERROR |
| `CANCEL;res` | `OK;FREE;res` | NOT_FOUND, CONFLICT (not reserved / not owner), HELPER_ERROR |
| `STATUS;res` | `OK;res;FREE;-;0` or `OK;res;RESERVED;owner;left_ms` | NOT_FOUND |
| `LIST` | `OK;S1:FREE:-:0,S2:RESERVED:A:1234,S3:FREE:-:0` | |
| `QUIT` | `OK;QUIT`, then connection is closed | |

Any op except HELLO/QUIT before HELLO -> `BAD_STATE`. client_id in REQ differs from HELLO's -> `BAD_REQUEST`.
Unknown op -> `UNKNOWN_OP`.

Event, sent to all clients that did HELLO:

    EVT;EXPIRED;<res>;<owner>

Client disconnect without QUIT does not cancel its reservations - they expire by TTL.

## Journal protocol (anonymous pipes, journal's stdin/stdout)

Server -> journal:

    J;<seq>;RESERVE;<res>;<owner>;<ttl_ms>
    J;<seq>;EXPIRE;<res>;<owner>;0
    J;<seq>;CANCEL;<res>;<owner>;0
    PROBE;<seq>;<token>
    END

Journal -> server: `ACK;<seq>` (`ACK;<seq>;<token>` for PROBE) or `NAK;<seq>;<reason>`.

State changes are committed only after ACK. Timeout 5 s. On EOF / write error / timeout
the journal is considered dead: PROBE, RESERVE, CANCEL -> `HELPER_ERROR`; STATUS, LIST still work.
Expiry that was not journaled leaves the resource RESERVED (logged as error).

## Log

`server_log.csv`: `time;pid;role;client_id;ref;op;result` (also printed to stdout).
