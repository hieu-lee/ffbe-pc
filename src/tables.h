// The tables of the server that was added to the game: 220 files with a row of JSON in each line, which it keeps as trees
// for ever and hardly reads. As the game does it they take 700 MB. Here each block of 64 KB is packed as soon as it is
// full and unpacked when somebody reads it.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

void table_opened(const char* path);  // the game reads this file next, if it is one of them
// Is this text the next row of that file? Then its memory comes from table_memory. The value is filled at once when the file
// was read before: the game keeps some twice, by another column.
bool table_row(std::string_view text, void* value, size_t size);
void table_row_done(const void* value, size_t size);
bool use_table_memory();  // for something else that stays
void* table_memory(size_t size);
void table_memory_written();  // all that was taken is filled
void* copy_memory(size_t size);  // for what may stay, too; packed when it was not changed for some time
void copy_free(void* p);         // see lazy_free
size_t table_rest(const void* p);  // up to the end of all tables
void pack_tables();  // from now on only some blocks stay unpacked: after the start, which reads all tables several times
std::string table_report();
bool table_fault(uint64_t address, bool write);  // for the handler of exceptions

std::vector<uint8_t> pack_block(const uint64_t* words, size_t n);
void unpack_block(const uint8_t* packed, uint64_t* words, size_t n);
