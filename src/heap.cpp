// operator new and delete of this program use the same fast heap as malloc of the game.
#include <mimalloc-new-delete.h>
#include <windows.h>

// mimalloc finds the heap of a thread in a slot of Windows, because thread variables of mingw are slow.
// It only reserves that slot itself when Visual C++ compiles it.
extern "C" size_t _mi_win_tls_offset;
static void NTAPI reserve_heap_slot(void*, DWORD reason, void*) {
    if (reason != DLL_PROCESS_ATTACH) return;
    DWORD slot = TlsAlloc();
    if (slot >= TLS_MINIMUM_AVAILABLE) abort();  // more slots are somewhere else; the first ones are free this early
    _mi_win_tls_offset = slot * sizeof(void*);
}
// Windows calls this before the first constructor.
__attribute__((section(".CRT$XLB"), used)) static const PIMAGE_TLS_CALLBACK before_all = reserve_heap_slot;
