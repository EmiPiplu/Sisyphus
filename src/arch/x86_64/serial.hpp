#pragma once

#include <stdint.h>

namespace serial {

    void init();

    void put(char c);
    void write(const char* text);
    void hex(uint64_t value);

	namespace raw {
		void put(char c);
		void write(const char* text);
		void hex(uint64_t value);
	}
	
}