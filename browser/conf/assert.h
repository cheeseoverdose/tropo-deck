// In place of the C library's: a page that has got the browser into a state it can't be in closes the browser, and says where.
// (NDEBUG is defined all the same: NetSurf's libraries print their every step without it)
#undef assert
#ifndef FRONT_ASSERT_H
#define FRONT_ASSERT_H
void web_assert(const char *file, int line) __attribute__((noreturn, cold));
#endif
#define assert(x) ((x) ? (void)0 : web_assert(__FILE_NAME__, __LINE__))
#ifndef __cplusplus
#undef static_assert
#define static_assert _Static_assert
#endif
