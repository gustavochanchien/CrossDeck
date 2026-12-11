// CrossInk WASM Starter App: Hello Counter
// Demonstrates drawing, 6-button input, sandboxed SD KV persistence, and Zero-Wi-Fi QR export.
//
// Build with LLVM clang (wasm32 target):
//   clang --target=wasm32 -Os -nostdlib -Wl,--no-entry -Wl,--allow-undefined \
//     -Wl,--initial-memory=65536 -Wl,--max-memory=65536 \
//     -Wl,--export=on_init -Wl,--export=on_input -Wl,--export=on_render \
//     -o app.wasm hello.c

#include <stdint.h>

#define CI_IMPORT(name) __attribute__((import_module("crossink"), import_name(name)))
#define CI_EXPORT(name) __attribute__((export_name(name)))

CI_IMPORT("screen_w") extern int32_t ci_screen_w(void);
CI_IMPORT("screen_h") extern int32_t ci_screen_h(void);
CI_IMPORT("clear") extern void ci_clear(int32_t white);
CI_IMPORT("rect") extern void ci_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t fill, int32_t black);
CI_IMPORT("text") extern int32_t ci_text(int32_t x, int32_t y, const char* ptr, int32_t len, int32_t size, int32_t bold);
CI_IMPORT("kv_read") extern int32_t ci_kv_read(const char* k, int32_t klen, void* dst, int32_t cap);
CI_IMPORT("kv_write") extern int32_t ci_kv_write(const char* k, int32_t klen, const void* src, int32_t len);
CI_IMPORT("qr_export") extern void ci_qr_export(const char* t, int32_t tlen, const char* p, int32_t plen);

static int32_t g_count = 0;

static int32_t format_count(char* buf) {
  const char prefix[] = "Count: ";
  int32_t pos = 0;
  for (int i = 0; i < 7; ++i) buf[pos++] = prefix[i];

  int32_t v = g_count < 0 ? 0 : g_count;
  char digits[12];
  int32_t d = 0;
  if (v == 0) {
    digits[d++] = '0';
  } else {
    while (v > 0 && d < 12) {
      digits[d++] = (char)('0' + (v % 10));
      v /= 10;
    }
  }
  while (d > 0) buf[pos++] = digits[--d];
  return pos;
}

CI_EXPORT("on_init")
void on_init(void) {
  int32_t saved = 0;
  if (ci_kv_read("count", 5, &saved, 4) == 4 && saved >= 0) {
    g_count = saved;
  } else {
    g_count = 0;
  }
}

CI_EXPORT("on_input")
int32_t on_input(int32_t btn, int32_t pressed) {
  if (!pressed) return 0;
  if (btn == 0 || btn == 4) {  // Up or Select -> +1
    g_count += 1;
    ci_kv_write("count", 5, &g_count, 4);
    return 1;
  }
  if (btn == 1) {  // Down -> -1 (min 0)
    if (g_count > 0) g_count -= 1;
    ci_kv_write("count", 5, &g_count, 4);
    return 1;
  }
  if (btn == 3) {  // Right (>) -> Zero-Wi-Fi QR export
    char msg[24];
    int32_t n = format_count(msg);
    ci_qr_export("Hello Counter", 13, msg, n);
    return 1;
  }
  if (btn == 5) {  // Back -> exit
    return 2;
  }
  return 0;
}

CI_EXPORT("on_render")
void on_render(void) {
  const int32_t w = ci_screen_w();
  const int32_t h = ci_screen_h();
  const int32_t boxX = 36;
  const int32_t boxW = w - 72;
  const int32_t boxH = h - 76;
  ci_clear(1);
  ci_rect(boxX, 24, boxW, boxH, 0, 1);
  ci_rect(boxX, 96, boxW, 2, 1, 1);
  ci_text(boxX + 20, 48, "Hello Counter", 13, 2, 1);

  char line[24];
  int32_t n = format_count(line);
  ci_text(boxX + 20, 160, line, n, 2, 1);
  ci_text(boxX + 20, 24 + boxH - 36, "UP/OK:+1  DOWN:-1  >:QR  BACK:Exit", 34, 0, 0);
}
