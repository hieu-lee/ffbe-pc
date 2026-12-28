// A sampling profiler for the game thread: where time goes in translated and in our own code.
#pragma once
#include <string>
void note_frame(double work, double whole);  // seconds: what the program did, and since the last frame
std::string frame_report();                 // about the frames since the last report
void profile_start();  // samples the calling thread from now on
void profile_stop(const std::wstring& report, const std::string& under = "");  // only what is called by functions with that in the name, or a number: only frames of so many milliseconds
extern bool trace_memory;        // debugging: who takes memory and never gives it back
void trace_memory_calls();
void mark_leaks();
std::string leak_report(bool all_blocks);
std::string memory_report(bool details);  // where the memory of the process goes; with details it takes a second
