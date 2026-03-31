// Variant registry -- simple static array, no dynamic allocation.
#include "variant/variant.h"
#include <cstring>

static VariantDef s_variants[64];
static int s_variant_count = 0;

void register_variant(const VariantDef& v) {
    // Skip duplicate registrations (same name)
    for (int i = 0; i < s_variant_count; i++) {
        if (std::strcmp(s_variants[i].name, v.name) == 0) return;
    }
    if (s_variant_count < 64) {
        s_variants[s_variant_count++] = v;
    }
}

const VariantDef* find_variant(const char* name) {
    for (int i = 0; i < s_variant_count; i++) {
        if (std::strcmp(s_variants[i].name, name) == 0) {
            return &s_variants[i];
        }
    }
    return nullptr;
}

int get_variant_count() {
    return s_variant_count;
}

const VariantDef* get_variants() {
    return s_variants;
}
