// A plugin library as one built against another usdcc's SDK would be: it has the entry point,
// and says it was built for another plugin Host, or, without USDCC_TEST_HOST_VERSION, says
// nothing, as one built before Hosts were numbered. The app must refuse it without calling it.
// Doesn't include usdcc/plugin/plugin.h: what it says is made up.
#include <cstddef>
#include <cstdlib>

#if defined(_WIN32)
#define TEST_EXPORT extern "C" __declspec(dllexport)
#else
#define TEST_EXPORT extern "C" __attribute__((visibility("default")))
#endif

TEST_EXPORT void usdcc_plugin_activate(void*) { std::abort(); }  // it would read a Host it doesn't know

#ifdef USDCC_TEST_HOST_VERSION
TEST_EXPORT int usdcc_plugin_host_version() { return USDCC_TEST_HOST_VERSION; }
TEST_EXPORT std::size_t usdcc_plugin_host_size() { return 8; }
#endif
