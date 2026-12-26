// The sanitizers' options, in a sanitizer build (USDCC_SANITIZE,
// docs/in-progress/STABILITY.md §2.1).
//
// Built into every program the tests run: the test programs, usdcc and usdcc_node
// (usdcc_sanitizer_options() in cmake/modules/UsdccSanitizers.cmake). A source of each
// program rather than of a library, as the sanitizer runtime only looks the functions up:
// nothing would pull them out of a static library. They are the defaults: ASAN_OPTIONS and
// UBSAN_OPTIONS in the environment add to them or change them.
//
// - detect_container_overflow=0: OpenUSD and Qt aren't instrumented. A std::vector one of them
//   filled doesn't have the marks the instrumented code expects, and reading it is reported as
//   an overflow that isn't one.
// - new_delete_type_mismatch=0: a check of what delete is told an object's size is, which
//   fires inside libraries that weren't built for it. OpenImageIO's TextureSystem::destroy()
//   deletes its 184 bytes as 1 whenever hdEmbree's render delegate goes (Linux, GCC).
// - detect_leaks=0: what the libraries allocate once and never free would be most of the
//   report (OpenUSD's registry, its Python modules). Leaks are a later step.
// - abort_on_error=1: a finding ends the program as a crash does, on every platform, so
//   CTest fails it.
#if defined(USDCC_SANITIZE)
extern "C" {
__attribute__((visibility("default"), used, no_sanitize("address"))) const char* __asan_default_options() {
    return "detect_container_overflow=0:new_delete_type_mismatch=0:detect_leaks=0:abort_on_error=1";
}
__attribute__((visibility("default"), used, no_sanitize("undefined"))) const char* __ubsan_default_options() {
    return "print_stacktrace=1";
}
}
#endif
