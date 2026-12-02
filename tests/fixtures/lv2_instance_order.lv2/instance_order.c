/* A test LV2 plugin that only counts its own instances.

   Qt plugins by rncbc (synthv1, drumkv1, samplv1, padthv1) keep their settings
   in one process-wide pointer that each instance sets and each one clears when
   it goes. A host that makes the new instance before freeing the old one leaves
   that pointer empty, and the plugin's Open and Save then do nothing at all.
   This records the most instances that were ever alive at once. */
#include <lv2/core/lv2.h>
#include <stdlib.h>

static int alive, mostAlive, created;

static LV2_Handle instantiate(const LV2_Descriptor* d, double rate, const char* path, const LV2_Feature* const* features)
{
    (void) d; (void) rate; (void) path; (void) features;
    ++created;
    if (++alive > mostAlive)
        mostAlive = alive;
    return (LV2_Handle) malloc(sizeof(float*));
}

static void connect(LV2_Handle h, uint32_t port, void* data) { (void) port; *(float**) h = (float*) data; }
static void run(LV2_Handle h, uint32_t n) { float* out = *(float**) h; if (out) for (uint32_t i = 0; i < n; ++i) out[i] = 0.0f; }
static void cleanup(LV2_Handle h) { --alive; free(h); }

static const LV2_Descriptor descriptor = { "https://djr-studio.invalid/test/instance-order", instantiate, connect, 0, run, 0, cleanup, 0 };

LV2_SYMBOL_EXPORT const LV2_Descriptor* lv2_descriptor(uint32_t index) { return index == 0 ? &descriptor : 0; }

/* Read by the test through dlsym. */
LV2_SYMBOL_EXPORT int instance_order_alive(void) { return alive; }
LV2_SYMBOL_EXPORT int instance_order_most_alive(void) { return mostAlive; }
LV2_SYMBOL_EXPORT int instance_order_created(void) { return created; }
LV2_SYMBOL_EXPORT void instance_order_reset(void) { mostAlive = alive; created = 0; }
