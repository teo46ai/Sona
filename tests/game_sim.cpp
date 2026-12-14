// SYNTHETIC game-like CPU load (iteration 11, game mode measurement). NOT a real game: results are not presented
// as real game FPS gains. N threads, each busy for workMs per frame at a fixed fps (NORMAL priority class).
// Frame time = from the planned start to the end of the work (priority contention/preemption lengthens it).
//   game_sim.exe [threads=cores] [s=20] [workMs=10] [fps=60]
// Output: GAME frames=N ft_p50=.. ft_p95=.. ft_p99=.. ft_max=.. late=K (ms; late = frame time > 1.5*workMs)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <timeapi.h>
#endif

using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) {
    const int hw = int(std::thread::hardware_concurrency());
    const int threads = argc > 1 ? std::atoi(argv[1]) : hw;
    const int secs = argc > 2 ? std::atoi(argv[2]) : 20;
    const double workMs = argc > 3 ? std::atof(argv[3]) : 10.0;
    const int fps = argc > 4 ? std::atoi(argv[4]) : 60;
#ifdef _WIN32
    timeBeginPeriod(1);   // 1 ms timer like games
#endif
    const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / fps));
    const auto work = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(workMs / 1000.0));
    const auto t0 = Clock::now() + std::chrono::milliseconds(300);
    const auto tEnd = t0 + std::chrono::seconds(secs);
    std::mutex m;
    std::vector<double> all;
    std::atomic<long> late{0};
    std::vector<std::thread> th;
    for (int i = 0; i < threads; ++i) {
        th.emplace_back([&] {
            std::vector<double> mine;
            volatile double sink = 0;
            for (auto sched = t0; sched < tEnd; sched += period) {
                std::this_thread::sleep_until(sched);
                const auto start = Clock::now();
                if (start - sched > period * 4) continue;   // far behind: skip a frame (like a game)
                while (Clock::now() - start < work) sink = sink + 1.0;   // busy work (open to priority contention)
                const double ft = std::chrono::duration<double, std::milli>(Clock::now() - sched).count();
                mine.push_back(ft);
                if (ft > workMs * 1.5) late.fetch_add(1);
            }
            std::lock_guard lk(m);
            all.insert(all.end(), mine.begin(), mine.end());
        });
    }
    for (auto& t : th) t.join();
    if (all.empty()) { std::printf("GAME frames=0\n"); return 1; }
    std::sort(all.begin(), all.end());
    auto pct = [&](double p) { return all[size_t(std::min<double>(double(all.size() - 1), p * double(all.size())))]; };
    std::printf("GAME threads=%d frames=%zu ft_p50=%.2f ft_p95=%.2f ft_p99=%.2f ft_max=%.2f late=%ld\n", threads, all.size(), pct(0.50), pct(0.95),
                pct(0.99), all.back(), late.load());
    return 0;
}
