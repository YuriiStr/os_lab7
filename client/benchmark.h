#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
// Навантажувальний тест Т7 (експеримент з N = 1, 5, 10 клієнтами)
int runBench(unsigned short port, int n, bool pause);