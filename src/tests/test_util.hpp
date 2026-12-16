#pragma once
#include <cstdio>

extern int g_failures;
extern int g_checks;
void CheckImpl(bool ok, const char* expr, const char* file, int line);

#define CHECK(expr) CheckImpl((expr), #expr, __FILE__, __LINE__)
