#include <stdio.h>

#ifndef APP_BUILD
#error "defines = APP_BUILD tidak diterapkan"
#endif

int main(void) {
#ifdef APP_ON_WINDOWS
  printf("windows\n");
#else
  printf("other\n");
#endif
  return 0;
}
