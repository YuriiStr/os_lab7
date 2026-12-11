#include "Benchmark.h"
#include "Connection.h"
#include "client.h"

struct WorkerResult {
    int ok = 0;
    int errors = 0;
    double rttSumMs = 0;
    Clock::time_point finished;
};

void pauseFor(bool enabled, const std::string& message) {
    if (!enabled) return;
    say(message + " Then press Enter.");
    std::string dummy;
    std::getline(std::cin, dummy);
}

int runBench(unsigned short port, int n, bool pause) {
    // 1. Підключаємо всі N клієнтів ще до початку вимірювання
    std::vector<std::unique_ptr<Connection>> clients;
    for (int i = 1; i <= n; ++i) {
        auto c = std::make_unique<Connection>("L" + std::to_string(i), false);
        if (!c->open(port)) return 1;
        const Reply r = c->request("HELLO");
        if (r.status != Reply::Ok) {
            say("HELLO failed for " + c->id() + " (status=" + std::to_string(r.status) +
                (r.text.empty() ? "" : ", " + r.text) + ")");
            return 1;
        }
        clients.push_back(std::move(c));
    }
    say("Connected clients: " + std::to_string(n) +
        ", PID " + std::to_string(GetCurrentProcessId()));
    pauseFor(pause, "Record initial server CPU time.");

    // 2. Потоки чекають спільного старту
    std::vector<WorkerResult> results(n);
    std::vector<std::thread> workers;
    std::mutex startMutex;
    std::condition_variable startCv;
    bool go = false;

    for (int i = 0; i < n; ++i) {
        workers.emplace_back([&, i] {
            {
                std::unique_lock<std::mutex> lock(startMutex);
                startCv.wait(lock, [&] { return go; });
            }
            Connection& c = *clients[i];
            WorkerResult& res = results[i];
            for (int k = 1; k <= PROBES_PER_CLIENT; ++k) {
                const std::string token = c.id() + "-" + std::to_string(k);
                const Reply r = c.request("PROBE;" + token);
                if (r.status == Reply::Ok && r.text == token) {
                    ++res.ok;
                    res.rttSumMs += r.rttMs;
                }
                else {
                    ++res.errors;
                }
            }
            res.finished = Clock::now();
            });
    }

    Clock::time_point start;
    {
        std::lock_guard<std::mutex> lock(startMutex);
        start = Clock::now();
        go = true;
    }
    startCv.notify_all();
    for (std::thread& t : workers) t.join();

    // 3. Підсумки: S, E, T, середній RTT, S/T
    int s = 0, e = 0;
    double rttSum = 0;
    Clock::time_point end = start;
    for (const WorkerResult& r : results) {
        s += r.ok;
        e += r.errors;
        rttSum += r.rttSumMs;
        if (r.finished > end) end = r.finished;
    }
    const double t = std::chrono::duration<double>(end - start).count();
    const double rtt = s ? rttSum / s : 0;
    const double rate = t > 0 ? s / t : 0;

    std::ostringstream report;
    report << std::fixed << std::setprecision(3)
        << "N=" << n << "  S/E=" << s << "/" << e << "  T=" << t << " s"
        << "  Avg RTT=" << rtt << " ms  S/T=" << std::setprecision(1) << rate << " req/s";
    say(report.str());

    {
        std::ifstream probe("bench_results.csv");
        const bool isNew = !probe.good() || probe.peek() == EOF;
        probe.close();
        std::ofstream out("bench_results.csv", std::ios::app);
        if (isNew) out << "N,S,E,T_s,RTT_avg_ms,throughput_rps\n";
        out << std::fixed << std::setprecision(4)
            << n << ',' << s << ',' << e << ',' << t << ',' << rtt << ',' << rate << '\n';
        if (!out) say("[WARN] Failed to write bench_results.csv");
    }

    // 4. RAM і CPU сервера знімаються до відключення клієнтів
    pauseFor(pause, "Record final server CPU time and Working Set.");

    for (auto& c : clients) {
        if (c->alive()) {
            c->expectClose();
            c->request("QUIT");
        }
        c->close();
    }
    return e == 0 ? 0 : 2;
}