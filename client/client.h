#pragma once

#include <string>
#include <vector>
#include <chrono>
#include <iostream>
#include <mutex>

using Clock = std::chrono::steady_clock;   // монотонний годинник

constexpr size_t MAX_REQUEST = 512;        // разом із '\n'
constexpr size_t MAX_REPLY = 4096;         // разом із '\n'
constexpr auto REPLY_TIMEOUT = std::chrono::seconds(10);
constexpr int PROBES_PER_CLIENT = 50;

void say(const std::string& text);
std::vector<std::string> split(const std::string& s, char sep);
void prompt(const std::string& text);