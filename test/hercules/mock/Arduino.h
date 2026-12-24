// Just enough of Arduino to compile the game rules on a PC
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <cctype>
typedef uint8_t byte;
typedef bool boolean;
#define F(s) s
#define HEX 16
#define DEC 10
unsigned long millis();
#define constrain(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
inline void delay(unsigned long) {}
inline long random(long n) { return n > 0 ? rand() % n : 0; }
inline long random(long a, long b) { return a + random(b - a); }
struct Print {
  virtual ~Print() {}
  virtual void text(const char *) {}
  void print(const char *s) { text(s); }
  void print(char c) { char b[2] = {c, 0}; text(b); }
  void print(long v, int base = DEC) { char b[24]; snprintf(b, sizeof(b), base == HEX ? "%lX" : "%ld", v); text(b); }
  void print(int v, int base = DEC) { print((long)v, base); }
  void print(unsigned v, int base = DEC) { print((long)v, base); }
  void print(unsigned long v, int base = DEC) { print((long)v, base); }
  template <class A> void println(A v) { print(v); text("\n"); }
  template <class A> void println(A v, int base) { print(v, base); text("\n"); }
  void println() { text("\n"); }
  void printf(const char *f, ...) { char b[256]; va_list a; va_start(a, f); vsnprintf(b, sizeof(b), f, a); va_end(a); text(b); }
};
struct SerialMock : Print { void text(const char *s) override { fputs(s, stderr); } };
extern SerialMock Serial;
