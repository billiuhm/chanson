#include <filesystem>
#include <iostream>
#include <fstream>
#include <cstdlib>
#include <thread>
#include <vector>
#include <atomic>
#include <chrono>
#include <string>
#include <mutex>

#include "windows.h"
#include "mmsystem.h"
// #pragma comment(lib, "winmm.lib")
// USE -lwinmm IN COMPILE COMMAND IF g++
// USE PRAGMA COMMENT IF cl
#undef max
#undef min

#define KEYTICK 10
#define LYRICTICK 50
int key = 0;

class timer {
public:
    timer() : start_time(std::chrono::high_resolution_clock::now()) {}

    void reset() {
        start_time = std::chrono::high_resolution_clock::now();
    }

    void pause() {
        if (!paused) {
            start_time_pause = std::chrono::high_resolution_clock::now();
            paused = true;
        }
    }

    void unpause() {
        if (paused) {
            auto end_time = std::chrono::high_resolution_clock::now();
            paused_time += std::chrono::duration<double>(end_time - start_time_pause).count();
            paused = false;
        }
    }

    double elapsed() const {
        double current_paused_time = 0;
        auto end_time = std::chrono::high_resolution_clock::now();
        if (paused) current_paused_time = paused_time + std::chrono::duration<double>(end_time - start_time_pause).count();
        else current_paused_time = paused_time;
        return std::chrono::duration<double>(end_time - start_time).count() - current_paused_time;
    }

private:
    std::chrono::time_point<std::chrono::high_resolution_clock> start_time;
    std::chrono::time_point<std::chrono::high_resolution_clock> start_time_pause;
    double paused_time = 0;
    bool paused = false;
};

inline void set_cursor(int x, int y) {
    std::cout << "\x1b[" << y << ";" << x << "H";
}

inline void clear_screen() {
    std::cout << "\x1b[2J\x1b[H";
}

int get_console_height_lines() {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut == INVALID_HANDLE_VALUE || hOut == nullptr) {
        return -1;
    }

    CONSOLE_SCREEN_BUFFER_INFO csbi{};
    if (!GetConsoleScreenBufferInfo(hOut, &csbi)) {
        return -1;
    }

    return static_cast<int>(csbi.srWindow.Bottom - csbi.srWindow.Top);
}

bool first_time = true;
std::atomic<bool> neu{false};
std::atomic<int> iteration{0};
std::vector<std::filesystem::path> queue;
MCI_OPEN_PARMSW openParams = {};

std::vector<bool> thread_kill;
std::vector<timer> chlog;
std::vector<double> lengths;

std::mutex mlog;
std::mutex valread;

void logf(std::string text) {
    mlog.lock();
    std::ofstream file("logs.txt", std::ios::trunc);
    file << text << "\n" << std::flush;
    mlog.unlock();
}

void iter_thread(int kill_switch) {
    std::filesystem::path file = queue[iteration];
    file.replace_extension(".lrc");
    
    std::vector<std::pair<double, std::string>> lyrics;

    if (std::filesystem::exists(file)) {
        std::ifstream input(file);
        std::string line;

        while (std::getline(input, line)) {
            if (line.size() >= 3 &&
            line[0] == '\xEF' && line[1] == '\xBB' && line[2] == '\xBF')
            line = line.substr(3);
            if (line.size() < 11) continue;
            if (line[0] != '[' || line[3] != ':' || line[6] != '.') continue;

            lyrics.push_back({double(((line[1] - '0') * 1000 * 60 * 10) +
                                     ((line[2] - '0') * 1000 * 60     ) +
                                     ((line[4] - '0') * 1000 * 10     ) +
                                     ((line[5] - '0') * 1000          ) +
                                     ((line[7] - '0') * 100           ) +
                                     ((line[8] - '0') * 10            )), line.substr(10)});

            if (lyrics[lyrics.size() - 1].second.size() > 2 && lyrics[lyrics.size() - 1].second[0] == ' ') lyrics[lyrics.size() - 1].second.erase(0,1);
        }
    }
    
    while (true) {
        valread.lock();
        if (thread_kill[kill_switch]) { valread.unlock(); break; }
        double position = chlog[kill_switch].elapsed() * 1000.0;
        double length = lengths[kill_switch];
        valread.unlock();

        double progress = (double)position / length * 100.0;

        if (length > 0) {
            if (progress >= 99.9 && !neu) {
                (iteration == queue.size() - 1) ? iteration = 0 : iteration++;
                neu = true;
                break;
            }

            clear_screen();

            double current = double(position);
            int lcmv = 0;
            double lcm = -1.0;
            for (int i = 0; i < (int)lyrics.size(); ++i) {
                double t = lyrics[i].first;
                if (t <= current && t > lcm) {
                    lcm  = t;
                    lcmv = i;
                }
            }

            int next_lyric = 0;    // ms
            int current_lyric = (lcm < 0) ? -1 : lcmv; // index
            for (int i = 0; i < lyrics.size(); ++i) {
                if (lyrics[i].first - position > 0) { 
                    current_lyric = i - 1;
                    next_lyric = lyrics[i].first - position; 
                    break;
                }
            }

            int height = get_console_height_lines();
            int start  = std::max(0, (int)lcmv - height);
            int end    = std::min((int)lyrics.size(), lcmv + height);
            for (int i = start; i < end; ++i) {
                if (i == current_lyric) {
                    std::cout << "\033[1m" << lyrics[i].second << "\033[0m\n";
                } else {
                    std::cout << lyrics[i].second << "\n";
                }
            }

            std::cout << std::flush;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(LYRICTICK));
    }
}

void music_thread() {
    int focused_t = -1;
    int key = 0;
    neu = true;

    while (true) {
        if (neu) {
            if (!first_time) mciSendCommandW(openParams.wDeviceID, MCI_CLOSE, 0, 0);
            std::wstring wfilename = queue[iteration].wstring(); // dangling pointer if .string().c_str();
            openParams.lpstrElementName = wfilename.c_str();
            openParams.lpstrDeviceType  = nullptr;

            MCIERROR error = 0;
            error = mciSendCommandW(0, MCI_OPEN, MCI_OPEN_ELEMENT, (DWORD_PTR)&openParams);

            if (error != 0) {
                char msg[256] = {};
                mciGetErrorStringA(error, msg, sizeof(msg));
                logf("DEATH 1 " + std::to_string(error) + " - " + msg + '\n');
                exit(1);
            }

            MCI_SET_PARMS setParams = {};
            setParams.dwTimeFormat = MCI_FORMAT_MILLISECONDS;
            for (int tries = 0; tries < 100; ++tries) {
                error = mciSendCommandW(openParams.wDeviceID, MCI_SET, MCI_SET_TIME_FORMAT, (DWORD_PTR)&setParams);
                if (error != 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));
                else break;
            }

            if (error != 0) {
                char msg[256] = {};
                mciGetErrorStringA(error, msg, sizeof(msg));
                logf("DEATH 2 " + std::to_string(error) + " - " + msg + '\n');
                exit(1);
            }

            MCI_PLAY_PARMS playParams = {};
            playParams.dwFrom = 0;
            for (int tries = 0; tries < 100; ++tries) {
                error = mciSendCommandW(openParams.wDeviceID, MCI_PLAY, MCI_FROM, (DWORD_PTR)&playParams);
                if (error != 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));
                else break;
            }

            if (error != 0) {
                char msg[256] = {};
                mciGetErrorStringA(error, msg, sizeof(msg));
                logf("DEATH 3 " + std::to_string(error) + " - " + msg + '\n');
                exit(1);
            }

            DWORD length = 0;
            for (int tries = 0; tries < 100 && length == 0; ++tries) {
                MCI_STATUS_PARMS lp = {};
                lp.dwItem = MCI_STATUS_LENGTH;
                if (mciSendCommandW(openParams.wDeviceID, MCI_STATUS, MCI_STATUS_ITEM, (DWORD_PTR)&lp) == 0) length = lp.dwReturn;
                if (length == 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));
                else break;
            }

            valread.lock();
            thread_kill.emplace_back(false);
            chlog.emplace_back();
            lengths.emplace_back(length);

            int idx = (int)thread_kill.size() - 1;
            if (thread_kill.size() > 1) thread_kill[idx - 1] = true;
            std::thread(iter_thread, idx).detach();
            focused_t = idx;
            valread.unlock();

            neu = false;
            first_time = false;
        }

        if (GetAsyncKeyState(VK_CONTROL) & 0x8000) {
            if ((GetAsyncKeyState(VK_UP) & 0x8000) && key != 1) {
                mciSendCommandW(openParams.wDeviceID, MCI_RESUME, 0, 0);
                chlog[focused_t].unpause();
                key = 1;
            } else if ((GetAsyncKeyState(VK_DOWN) & 0x8000) && key != 2) {
                mciSendCommandW(openParams.wDeviceID, MCI_PAUSE, 0, 0);
                chlog[focused_t].pause();
                key = 2;
            } else if ((GetAsyncKeyState(VK_RIGHT) & 0x8000) && key != 3) {
                neu = true;
                (iteration == queue.size() - 1) ? iteration = 0 : iteration++;
                key = 3;
            } else if ((GetAsyncKeyState(VK_LEFT) & 0x8000) && key != 4) {
                neu = true;
                (iteration == 0) ? iteration = queue.size() - 1 : iteration--;
                key = 4;
            } else {
                key = 0;
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(KEYTICK));
    }
}

int main() {
    std::filesystem::path sound = std::filesystem::current_path() / "songs";
    std::cout << sound.string() << " Found\n" << std::flush;
    std::string log;

    for (auto const& dir_entry : std::filesystem::directory_iterator{sound}) {
        std::string ext = dir_entry.path().extension().string();
        if (ext == ".mp3" || ext == ".wav") {
            queue.emplace_back(dir_entry.path());
            log += dir_entry.path().string() + '\n';
            std::cout << dir_entry.path().string() << std::endl; // endl for flush
        }
    }

    logf(log);
    clear_screen();
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    clear_screen();
    std::cout << "Loaded!\nPress ⇧ to start playing " << queue[iteration].filename() << std::flush;

    while (true) {
        if ((GetAsyncKeyState(VK_UP) & 0x8000)) {
            music_thread();
            break;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    return 0;
}
