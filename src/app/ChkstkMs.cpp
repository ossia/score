// The SDK's static zlib-ng is built with a MinGW toolchain: its chorba CRC32
// objects call MinGW's stack probe, which the MSVC runtime does not provide.
// Every MSVC executable that links the static plug-ins needs this definition.
extern "C" void ___chkstk_ms(void) { }
