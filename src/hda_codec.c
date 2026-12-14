/* SPDX-License-Identifier: MPL-2.0 */
#include "hda_codec.h"

// Intel High Definition Audio specification, sections 7.3.3 and 7.3.4.
static bool query(struct HdaCodec* codec, unsigned node, unsigned verb, unsigned payload, uint32_t* result)
{
    return codec->command(
        codec->context, ((uint32_t)codec->address << 28) | (node << 20) | (verb << 8) | payload, result);
}

static bool set(struct HdaCodec* codec, unsigned node, unsigned verb, unsigned payload)
{
    uint32_t ignored;
    return query(codec, node, verb, payload, &ignored);
}

static bool parameter(struct HdaCodec* codec, unsigned node, unsigned id, uint32_t* value)
{
    return query(codec, node, 0xf00, id, value);
}

static bool converter(struct HdaCodec* codec, unsigned node, uint32_t caps)
{
    uint32_t pcm, formats;
    unsigned owner = (caps & 16) ? node : codec->group;

    return (caps & 1) && !(caps & (1u << 9)) && parameter(codec, owner, 10, &pcm) && (pcm & 0x20040) == 0x20040 &&
        parameter(codec, owner, 11, &formats) && (formats & 1);
}

static bool findPath(struct HdaCodec* codec, struct HdaPath* path, unsigned node, unsigned depth)
{
    if (!node || node > 127 || depth == HDA_PATH_LENGTH) {
        return false;
    }

    for (unsigned i = 0; i < depth; ++i) {
        if (path->nodes[i] == node) {
            return false;
        }
    }

    uint32_t caps, list;
    if (!parameter(codec, node, 9, &caps)) {
        return false;
    }

    path->nodes[depth] = node;
    unsigned type = (caps >> 20) & 15;
    if (type == 0) {
        if (!converter(codec, node, caps)) {
            return false;
        }
        path->length = depth + 1;
        return true;
    }
    if ((type != 2 && type != 3 && (type != 4 || depth)) || !parameter(codec, node, 14, &list)) {
        return false;
    }

    unsigned bits = (list & 128) ? 16 : 8;
    unsigned range = 1u << (bits - 1);
    unsigned previous = 0, index = 0;
    uint32_t packed = 0;

    for (unsigned i = 0; i < (list & 127); ++i) {
        if (!(i % (32 / bits)) && !query(codec, node, 0xf02, i, &packed)) {
            return false;
        }
        unsigned last = packed & (range - 1);
        unsigned first = (packed & range) ? previous + 1 : last;
        if (!first || last > 127 || first > last || ((packed & range) && !previous)) {
            return false;
        }
        for (unsigned input = first; input <= last; ++input, ++index) {
            // Input amplifier indices occupy four bits in the gain/mute verb.
            if (index >= 256 || ((caps & 2) && index >= 16)) {
                return false;
            }
            path->connections[depth] = index;
            if (findPath(codec, path, input, depth + 1)) {
                return true;
            }
        }
        previous = last;
        packed >>= bits;
    }
    return false;
}

bool hdaFindAnalog(struct HdaCodec* codec)
{
    uint32_t groups;
    if (!parameter(codec, 0, 4, &groups)) {
        return false;
    }

    unsigned first = (groups >> 16) & 255;
    for (unsigned group = first; group < first + (groups & 255) && group <= 127; ++group) {
        uint32_t type, nodes;
        if (!parameter(codec, group, 5, &type) || (type & 255) != 1 || !parameter(codec, group, 4, &nodes)) {
            continue;
        }

        codec->group = group;
        codec->speaker.length = 0;
        codec->headphone.length = 0;
        unsigned start = (nodes >> 16) & 255;
        for (unsigned n = start; n < start + (nodes & 255) && n <= 127; ++n) {
            uint32_t caps, pins, config;
            if (!parameter(codec, n, 9, &caps) || ((caps >> 20) & 15) != 4 || (caps & (1u << 9)) ||
                !parameter(codec, n, 12, &pins) || !(pins & 16) || !query(codec, n, 0xf1c, 0, &config) ||
                (config >> 30) == 1) {
                continue;
            }

            unsigned device = (config >> 20) & 15;
            struct HdaPath* path;
            if (device == 1 && !codec->speaker.length) {
                path = &codec->speaker;
            } else if (device == 2 && (pins & 4) && !codec->headphone.length) {
                path = &codec->headphone;
            } else {
                continue;
            }
            if (findPath(codec, path, n, 0)) {
                path->pin_caps = pins;
            }
        }
        if (codec->speaker.length || codec->headphone.length) {
            codec->routing_valid = false;
            return true;
        }
    }
    return false;
}

static bool outputPin(struct HdaCodec* codec, const struct HdaPath* path, bool enabled)
{
    if (!path->length) {
        return true;
    }
    unsigned pin = path->nodes[0];
    unsigned control = enabled ? 0x40 | ((path->pin_caps & 8) ? 0x80 : 0) : 0;

    if (!set(codec, pin, 0x707, control)) {
        return false;
    }
    if (path->pin_caps & (1u << 16)) {
        uint32_t eapd;
        if (!query(codec, pin, 0xf0c, 0, &eapd) || !set(codec, pin, 0x70c, (eapd & ~2u) | (enabled ? 2 : 0))) {
            return false;
        }
    }
    return true;
}

bool hdaRouteAnalog(struct HdaCodec* codec)
{
    bool headphones = false;
    if (codec->headphone.length) {
        uint32_t sense;
        if (!query(codec, codec->headphone.nodes[0], 0xf09, 0, &sense)) {
            return false;
        }
        headphones = (sense & 0x80000000u) != 0;
    }
    if (codec->routing_valid && headphones == codec->headphone_active) {
        return true;
    }

    // Disable the old output before enabling the other one.
    if (!outputPin(codec, &codec->speaker, false) || !outputPin(codec, &codec->headphone, false) ||
        !outputPin(codec, headphones ? &codec->headphone : &codec->speaker, true)) {
        /* Pin control may have succeeded before the external amplifier verb failed. */
        outputPin(codec, &codec->speaker, false);
        outputPin(codec, &codec->headphone, false);
        codec->routing_valid = false;
        return false;
    }
    codec->headphone_active = headphones;
    codec->routing_valid = true;
    return true;
}

static bool amplifier(struct HdaCodec* codec, unsigned node, uint32_t caps, bool input, unsigned index)
{
    uint32_t gain;
    unsigned owner = (caps & 8) ? node : codec->group;
    if (!parameter(codec, owner, input ? 13 : 18, &gain)) {
        return false;
    }

    // Use the advertised 0 dB step, preserving unity gain in the analog path.
    unsigned payload = (input ? 0x4000 | (index << 8) : 0x8000) | 0x3000 | (gain & 127);
    return set(codec, node, 0x300, payload);
}

static bool enablePath(struct HdaCodec* codec, const struct HdaPath* path, unsigned stream)
{
    for (unsigned i = path->length; i; --i) {
        unsigned node = path->nodes[i - 1];
        uint32_t caps;
        if (!parameter(codec, node, 9, &caps) || ((caps & (1u << 10)) && !set(codec, node, 0x705, 0))) {
            return false;
        }
        unsigned type = (caps >> 20) & 15;
        if (type == 0) {
            if (!set(codec, node, 0x200, 0x11) || !set(codec, node, 0x706, stream << 4)) {
                return false;
            }
        } else if (type != 2 && !set(codec, node, 0x701, path->connections[i - 1])) {
            return false;
        }
        if ((caps & 4) && !amplifier(codec, node, caps, false, 0)) {
            return false;
        }
        if (caps & 2) {
            // Mixers may have live input sources. Do not mix microphones into playback.
            if (type == 2) {
                uint32_t list;
                if (!parameter(codec, node, 14, &list) || (list & 128) || (list & 127) > 16) {
                    return false;
                }
                for (unsigned input = 0; input < (list & 127); ++input) {
                    if (!set(codec, node, 0x300, 0x7080 | (input << 8))) {
                        return false;
                    }
                }
            }
            if (!amplifier(codec, node, caps, true, path->connections[i - 1])) {
                return false;
            }
        }
    }
    return true;
}

void hdaMuteAnalog(struct HdaCodec* codec)
{
    outputPin(codec, &codec->speaker, false);
    outputPin(codec, &codec->headphone, false);
    if (codec->speaker.length) {
        set(codec, codec->speaker.nodes[codec->speaker.length - 1], 0x706, 0);
    }
    if (codec->headphone.length) {
        set(codec, codec->headphone.nodes[codec->headphone.length - 1], 0x706, 0);
    }
    codec->routing_valid = false;
}

bool hdaEnableAnalog(struct HdaCodec* codec, unsigned stream)
{
    if (!stream || stream > 15 || (!codec->speaker.length && !codec->headphone.length)) {
        return false;
    }

    hdaMuteAnalog(codec);
    if (!set(codec, codec->group, 0x705, 0) || !enablePath(codec, &codec->speaker, stream) ||
        !enablePath(codec, &codec->headphone, stream) || !hdaRouteAnalog(codec)) {
        hdaMuteAnalog(codec);
        return false;
    }
    return true;
}
