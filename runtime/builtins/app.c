// WayLang program entry point and small runtime builtins.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "../internal.h"

// Emitted by the compiler for the user's `func main()`.
extern void way_user_main(void);

// --- diagnostics ----------------------------------------------------------

// The compiler updates these before every statement, so an abort can name the
// source line it happened on. They are null and zero before the first one.
const char *way_cur_file = NULL;
int64_t way_cur_line = 0;

void way_fatal(const char *fmt, ...) {
  fflush(stdout);
  if (way_cur_file != NULL) {
    fprintf(stderr, "%s:%lld: runtime error: ", way_cur_file,
            (long long)way_cur_line);
  } else {
    fputs("runtime error: ", stderr);
  }
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  fflush(stderr);
  exit(1);
}

// --- integer division -----------------------------------------------------

// LLVM's sdiv/srem trap on zero. These helpers turn that into a reported
// runtime error, which also carries the current source position.
int64_t way_int_div(int64_t a, int64_t b) {
  if (b == 0) {
    way_fatal("integer division by zero");
  }
  if (a == INT64_MIN && b == -1) {
    way_fatal("integer overflow in division");
  }
  return a / b;
}

int64_t way_int_mod(int64_t a, int64_t b) {
  if (b == 0) {
    way_fatal("integer modulo by zero");
  }
  if (a == INT64_MIN && b == -1) {
    return 0;
  }
  return a % b;
}

// --- os -------------------------------------------------------------------

void way_os_exit(int64_t code) {
  fflush(stdout);
  exit((int)code);
}

void *way_os_getenv(void *name) {
  char *key = (char *)malloc((size_t)way_str_len(name) + 1);
  if (key == NULL) {
    way_fatal("out of memory in os.getenv");
  }
  memcpy(key, way_str_bytes(name), (size_t)way_str_len(name));
  key[way_str_len(name)] = '\0';
  const char *value = getenv(key);
  free(key);
  if (value == NULL) {
    return NULL;
  }
  return way_str_from_cstr(value);
}

WaySlice way_os_args(void) {
  WaySlice out;
  int argc = way_rt_argc();
  char **argv = way_rt_argv();
  int64_t n = argc > 1 ? argc - 1 : 0;
  out.data = way_seq_alloc(n, (int64_t)sizeof(void *));
  out.len = n;
  out.cap = n;
  void **slots = (void **)out.data;
  for (int64_t i = 0; i < n; i++) {
    slots[i] = way_str_from_cstr(argv[i + 1]);
  }
  return out;
}

// --- files and standard input ---------------------------------------------

// file_error builds an error string from a prefix and a path. It is a managed
// string, so the collector traces it like any other error.
static void *file_error(const char *prefix, void *path) {
  void *head = way_str_from_cstr(prefix);
  void *tail = path != NULL ? path : way_str_from_cstr("");
  return way_error_new(way_str_concat(head, tail));
}

void way_os_read_file(WayStrErr *out, void *path) {
  out->value = NULL;
  out->err = NULL;
  const char *name = path != NULL ? way_str_bytes(path) : "";
  FILE *f = fopen(name, "rb");
  if (f == NULL) {
    out->err = file_error("cannot read file: ", path);
    return;
  }
  size_t cap = 4096;
  size_t len = 0;
  char *buf = (char *)malloc(cap);
  if (buf == NULL) {
    fclose(f);
    way_fatal("out of memory reading a file");
  }
  for (;;) {
    if (len == cap) {
      char *grown = (char *)realloc(buf, cap * 2);
      if (grown == NULL) {
        free(buf);
        fclose(f);
        way_fatal("out of memory reading a file");
      }
      buf = grown;
      cap *= 2;
    }
    size_t n = fread(buf + len, 1, cap - len, f);
    len += n;
    if (n == 0) {
      break;
    }
  }
  bool failed = ferror(f) != 0;
  fclose(f);
  if (failed) {
    free(buf);
    out->err = file_error("cannot read file: ", path);
    return;
  }
  out->value = way_str_from_bytes(buf, (int64_t)len);
  free(buf);
}

void *way_os_write_file(void *path, void *data) {
  const char *name = path != NULL ? way_str_bytes(path) : "";
  FILE *f = fopen(name, "wb");
  if (f == NULL) {
    return file_error("cannot write file: ", path);
  }
  int64_t len = way_str_len(data);
  if (len > 0 && fwrite(way_str_bytes(data), 1, (size_t)len, f) != (size_t)len) {
    fclose(f);
    return file_error("cannot write file: ", path);
  }
  if (fclose(f) != 0) {
    return file_error("cannot write file: ", path);
  }
  return NULL;
}

void way_os_read_line(WayStrBool *out) {
  out->value = NULL;
  out->ok = false;
  int ch = fgetc(stdin);
  if (ch == EOF) {
    return;
  }
  size_t cap = 128;
  size_t len = 0;
  char *buf = (char *)malloc(cap);
  if (buf == NULL) {
    way_fatal("out of memory reading standard input");
  }
  while (ch != EOF && ch != '\n') {
    if (len == cap) {
      char *grown = (char *)realloc(buf, cap * 2);
      if (grown == NULL) {
        free(buf);
        way_fatal("out of memory reading standard input");
      }
      buf = grown;
      cap *= 2;
    }
    buf[len++] = (char)ch;
    ch = fgetc(stdin);
  }
  // Accepted from either platform: a CRLF file read on a system that does not
  // translate line endings still yields the line without its carriage return.
  if (len > 0 && buf[len - 1] == '\r') {
    len--;
  }
  out->value = way_str_from_bytes(buf, (int64_t)len);
  out->ok = true;
  free(buf);
}

// --- time -----------------------------------------------------------------

int64_t way_time_now(void) {
#ifdef _WIN32
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  uint64_t t = ((uint64_t)ft.dwHighDateTime << 32) | (uint64_t)ft.dwLowDateTime;
  // 100ns ticks since 1601-01-01 to milliseconds since the Unix epoch.
  return (int64_t)((t - 116444736000000000ULL) / 10000ULL);
#else
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
#endif
}

void way_time_sleep(int64_t ms) {
  if (ms <= 0) {
    return;
  }
#ifdef _WIN32
  Sleep((DWORD)ms);
#else
  struct timespec ts;
  ts.tv_sec = (time_t)(ms / 1000);
  ts.tv_nsec = (long)((ms % 1000) * 1000000);
  nanosleep(&ts, NULL);
#endif
}

// --- math -----------------------------------------------------------------

double way_math_sqrt(double v) { return sqrt(v); }
double way_math_pow(double a, double b) { return pow(a, b); }
double way_math_floor(double v) { return floor(v); }
double way_math_ceil(double v) { return ceil(v); }
double way_math_round(double v) { return round(v); }
double way_math_abs(double v) { return fabs(v); }

int64_t way_math_min(int64_t a, int64_t b) { return a < b ? a : b; }
int64_t way_math_max(int64_t a, int64_t b) { return a > b ? a : b; }

// --- entry ----------------------------------------------------------------

int main(int argc, char **argv) {
  way_rt_init(argc, argv);
  way_user_main();
  fflush(stdout);
  return 0;
}
