/* SPDX-License-Identifier: MPL-2.0 */
#include "hda_codec.h"

#include <assert.h>
#include <stdio.h>

struct Fixture {
    bool headphones;
    bool sense_failure;
    bool enable_failure;
    unsigned writes;
    unsigned control[6];
    unsigned stream;
};

static bool command(void* context, uint32_t word, uint32_t* result)
{
    struct Fixture* f = context;
    unsigned node = (word >> 20) & 255;
    unsigned verb = (word >> 8) & 4095;
    unsigned payload = word & 255;
    *result = 0;

    if (verb == 0xf00) {
        switch (payload) {
            case 4:
                *result = node ? 0x20004 : 0x10001;
                break;
            case 5:
                *result = node == 1;
                break;
            case 9:
                *result = node == 2 ? 1 : node == 3 ? 0x200000 : 0x400000;
                break;
            case 10:
                *result = 0x20040;
                break;
            case 11:
                *result = 1;
                break;
            case 12:
                *result = node == 5 ? 0x1c : 0x10;
                break;
            case 14:
                *result = node == 2 ? 0 : 1;
                break;
        }
    } else if (verb == 0xf1c) {
        *result = (node == 5 ? 2u : 1u) << 20;
    } else if (verb == 0xf02) {
        *result = node == 3 ? 2 : 3;
    } else if (verb == 0xf09) {
        if (f->sense_failure) {
            return false;
        }
        *result = f->headphones ? 0x80000000u : 0;
    } else if (verb == 0x707) {
        if (payload && f->enable_failure) {
            return false;
        }
        assert(node < 6);
        f->control[node] = payload;
        assert(!f->control[4] || !f->control[5]);
        ++f->writes;
    } else if (verb == 0x706) {
        f->stream = payload;
        ++f->writes;
    } else {
        assert(verb == 0x200 || verb == 0x701 || verb == 0x705);
        ++f->writes;
    }
    return true;
}

int main(void)
{
    struct Fixture f = {0};
    struct HdaCodec codec = {.context = &f, .command = command};
    assert(hdaFindAnalog(&codec));
    assert(!f.writes);
    assert(codec.speaker.nodes[0] == 4 && codec.headphone.nodes[0] == 5);
    assert(codec.speaker.length == 3 && codec.headphone.length == 3);
    assert(!hdaEnableAnalog(&codec, 0));
    assert(hdaEnableAnalog(&codec, 1));
    assert(f.stream == 16 && f.control[4] == 0x40 && !f.control[5]);
    unsigned writes = f.writes;
    assert(hdaRouteAnalog(&codec) && f.writes == writes);

    f.headphones = true;
    f.enable_failure = true;
    assert(!hdaRouteAnalog(&codec));
    assert(!f.control[4] && !f.control[5] && !codec.routing_valid);
    f.enable_failure = false;
    assert(hdaRouteAnalog(&codec));
    assert(!f.control[4] && f.control[5] == 0xc0);
    f.sense_failure = true;
    assert(!hdaRouteAnalog(&codec));
    assert(!f.control[4] && f.control[5] == 0xc0);
    f.sense_failure = false;
    f.headphones = false;
    assert(hdaRouteAnalog(&codec));
    assert(f.control[4] == 0x40 && !f.control[5]);

    hdaMuteAnalog(&codec);
    assert(!f.control[4] && !f.control[5] && !f.stream);
    f.enable_failure = true;
    assert(!hdaEnableAnalog(&codec, 1));
    assert(!f.control[4] && !f.control[5] && !f.stream);
    puts("Analog topology, speaker/headphone exclusion, jack transitions and failure cleanup passed.");
    return 0;
}
