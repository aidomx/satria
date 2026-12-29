# Hybrid language supported

Tujuannya untuk mendukung multibahasa dalam satu project, simulasi:

```text
/mixed
  src
   a/c.c
   b/c.cpp
```

Rancangan `Satriafile` untuk mendukung multibahasa:
```Satriafile
# untuk use project
source = src
lang = c, cpp
compiler = cl, clang, gcc, clang++, g++
std = gnu11, c++17

# untuk use workspace
projects.mixed as m
m.source = src
m.lang = c, cpp
m.compiler = cl, clang, gcc, clang++, g++
m.std = gnu11, c++17
```
