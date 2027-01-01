// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 Pasukalu

#include <cstdio>
#include <string>

// Both translation units should observe the consumer's own flags, regardless
// of configuration or CRT. Only one links directly to KTX::ktx.
static int debugFlags() {
    int flags = 0;
#ifdef DEBUG
    flags |= 1;
#endif
#ifdef _DEBUG
    flags |= 2;
#endif
    return flags;
}

#ifdef USE_KTX
#include <ktx.h>

int linkedDebugFlags() { return debugFlags(); }
std::string errorMessage() { return ktxErrorString(KTX_SUCCESS); }
#else
int linkedDebugFlags();
std::string errorMessage();

int main() {
    if (linkedDebugFlags() != debugFlags()) {
        std::fprintf(stderr, "Debug flags differ: KTX consumer=%d, executable=%d\n",
                     linkedDebugFlags(), debugFlags());
        return 1;
    }
    return errorMessage().empty();
}
#endif
