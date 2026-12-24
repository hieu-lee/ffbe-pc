// Shared by the parts of the C library.
#pragma once
#include "guest.h"

// errno values of the phone
enum {
    kENOENT = 2, kEINTR = 4, kEBADF = 9, kEAGAIN = 11, kENOMEM = 12, kEACCES = 13, kEBUSY = 16, kEEXIST = 17, kENOTDIR = 20,
    kEISDIR = 21, kEINVAL = 22, kENOSPC = 28, kERANGE = 34, kEDEADLK = 35, kENOSYS = 38, kENOTEMPTY = 39, kEILSEQ = 84, kETIMEDOUT = 110,
};
int fail(int error);  // sets errno of the guest, returns -1

int encode_utf8(u32 c, char* s);
std::string from_wide32(const u32* s, u64 max);
i64 local_offset(i64 unix_time);
void random_bytes(void* p, size_t n);
void sleep_ns(i64 ns);
double text_to_double(const char* s, char** end);  // strtod with errno of the guest
int guest_open(const char* path, int flags);
bool fd_read_at(int fd, void* to, u64 size, i64 offset);  // zero fills after the end of the file
[[noreturn]] void quit_process(int code);

std::string format_text(const char* format, VaList& args);
std::string format_text(const char* format, Args& args);
