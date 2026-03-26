#pragma once
// Minimal JSON writer with proper string escaping.
// No external dependencies. Writes to FILE*.

#include <cstdio>
#include <cstring>
#include <string>

struct JsonWriter {
    FILE* f = nullptr;
    bool needs_comma = false;
    int depth = 0;

    explicit JsonWriter(FILE* file) : f(file) {}

    // ── Structure ──

    void begin_object() {
        comma_if_needed();
        std::fputc('{', f);
        needs_comma = false;
        depth++;
    }

    void end_object() {
        depth--;
        std::fputc('}', f);
        needs_comma = true;
    }

    void begin_array() {
        comma_if_needed();
        std::fputc('[', f);
        needs_comma = false;
        depth++;
    }

    void end_array() {
        depth--;
        std::fputc(']', f);
        needs_comma = true;
    }

    // ── Keys ──

    void key(const char* name) {
        comma_if_needed();
        write_escaped(name);
        std::fputc(':', f);
        needs_comma = false;
    }

    // ── Values ──

    void value_string(const char* s) {
        comma_if_needed();
        write_escaped(s);
        needs_comma = true;
    }

    void value_string(const std::string& s) {
        value_string(s.c_str());
    }

    void value_int(int v) {
        comma_if_needed();
        std::fprintf(f, "%d", v);
        needs_comma = true;
    }

    void value_uint(uint32_t v) {
        comma_if_needed();
        std::fprintf(f, "%u", v);
        needs_comma = true;
    }

    void value_float(float v) {
        comma_if_needed();
        // Use enough precision to round-trip, trim trailing zeros
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.6g", static_cast<double>(v));
        std::fputs(buf, f);
        needs_comma = true;
    }

    void value_bool(bool v) {
        comma_if_needed();
        std::fputs(v ? "true" : "false", f);
        needs_comma = true;
    }

    void value_null() {
        comma_if_needed();
        std::fputs("null", f);
        needs_comma = true;
    }

    // ── Key-value shortcuts ──

    void kv(const char* name, const char* v) { key(name); value_string(v); }
    void kv(const char* name, const std::string& v) { key(name); value_string(v); }
    void kv(const char* name, int v) { key(name); value_int(v); }
    void kv(const char* name, uint32_t v) { key(name); value_uint(v); }
    void kv(const char* name, float v) { key(name); value_float(v); }
    void kv(const char* name, bool v) { key(name); value_bool(v); }

    void kv_null(const char* name) { key(name); value_null(); }

private:
    void comma_if_needed() {
        if (needs_comma) std::fputc(',', f);
    }

    void write_escaped(const char* s) {
        std::fputc('"', f);
        for (const char* p = s; *p; p++) {
            unsigned char c = static_cast<unsigned char>(*p);
            switch (c) {
                case '"':  std::fputs("\\\"", f); break;
                case '\\': std::fputs("\\\\", f); break;
                case '\b': std::fputs("\\b", f);  break;
                case '\f': std::fputs("\\f", f);  break;
                case '\n': std::fputs("\\n", f);  break;
                case '\r': std::fputs("\\r", f);  break;
                case '\t': std::fputs("\\t", f);  break;
                default:
                    if (c < 0x20) {
                        // Control characters → \u00XX
                        std::fprintf(f, "\\u%04x", c);
                    } else {
                        // Printable ASCII and UTF-8 continuation bytes pass through
                        std::fputc(c, f);
                    }
                    break;
            }
        }
        std::fputc('"', f);
    }
};
