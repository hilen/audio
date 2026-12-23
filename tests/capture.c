#include "../native/ha.h"
#include <assert.h>

int main(void) {
    HaInput r = {0};
    r.device.pUserData = &r;
    assert(ma_pcm_rb_init(ma_format_s16, 2, 4, NULL, NULL, &r.queue) == MA_SUCCESS);
    int16_t samples[] = {1,-1,2,-2,3,-3,4,-4,5,-5};
    ha_capture(&r.device, NULL, samples, 5);
    assert(ha_lost(&r) == 1);
    HaBlock *b = ha_receive(&r, 3);
    assert(b && b->size == 12 && !memcmp(b->data, samples, 12));
    ha_drop(b);
    ha_capture(&r.device, NULL, samples, 2);
    b = ha_receive(&r, 8);
    assert(b && b->size == 12 && !memcmp(b->data, samples+6, 4));
    assert(!memcmp(b->data+4, samples, 8));
    ha_drop(b);
    b = ha_receive(&r, 8);
    assert(b && b->size == 0);
    ha_drop(b);
    ma_pcm_rb_uninit(&r.queue);
}
