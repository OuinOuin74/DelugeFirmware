#include "memory/general_memory_allocator.h"
#include <new>

// todo - make this work in unit tests, need to remove hard coded addresses in GMA
#if !IN_UNIT_TESTS
extern "C" {
void abort(void);
}

void* operator new(std::size_t n) noexcept(false) {
	// allocate on external RAM
	void* p = GeneralMemoryAllocator::get().allocExternal(n);
	if (!p) {
		abort();
	}
	return p;
}

void operator delete(void* p) {
	if (p) {
		delugeDealloc(p);
	}
}
#endif
