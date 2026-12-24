// A sampling profiler for the game thread: where time goes in translated and in our own code.
#pragma once
#include <string>
void profile_start();  // samples the calling thread from now on
void profile_stop(const std::wstring& report);
std::string memory_report();  // where the memory of the process goes
