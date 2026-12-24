// A sampling profiler for the game thread: where time goes in translated and in our own code.
#pragma once
#include <string>
void note_frame(double work, double whole);  // seconds: what the program did, and since the last frame
std::string frame_report();                 // about the frames since the last report
void profile_start();  // samples the calling thread from now on
void profile_stop(const std::wstring& report, const std::string& under = "");  // only what is called by functions with that in the name, or a number: only frames of so many milliseconds
std::string memory_report();  // where the memory of the process goes
