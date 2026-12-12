/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define HDA_PATH_LENGTH 16

struct HdaPath {
    uint8_t nodes[HDA_PATH_LENGTH];
    uint8_t connections[HDA_PATH_LENGTH];
    unsigned length;
    uint32_t pin_caps;
};

struct HdaCodec {
    void* context;
    bool (*command)(void* context, uint32_t verb, uint32_t* response);
    uint8_t address;
    uint8_t group;
    struct HdaPath speaker;
    struct HdaPath headphone;
    bool headphone_active;
    bool routing_valid;
};

bool hdaFindAnalog(struct HdaCodec* codec);
bool hdaEnableAnalog(struct HdaCodec* codec, unsigned stream);
bool hdaRouteAnalog(struct HdaCodec* codec);
void hdaMuteAnalog(struct HdaCodec* codec);
