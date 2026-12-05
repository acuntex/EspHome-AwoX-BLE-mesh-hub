// Opcodes of the mesh packets. No ESPHome or ESP-IDF headers, so tests/unit can build it.
#pragma once

#define C_REQUEST_STATUS 0xda
#define C_POWER 0xd0
#define C_COLOR 0xe2
#define C_SEQUENCE 0xc8
#define C_CANDLE_MODE 0xc9
#define C_COLOR_BRIGHTNESS 0xf2
#define C_WHITE_BRIGHTNESS 0xf1
#define C_WHITE_TEMPERATURE 0xf0
#define C_SEQUENCE_COLOR_DURATION 0xf5
#define C_SEQUENCE_FADE_DURATION 0xf6
#define COMMAND_ADDRESS 0xE0
#define COMMAND_ADDRESS_REPORT_QUERY 0xE1
#define COMMAND_DEVICE_INFO_QUERY 0xEA
#define COMMAND_GROUP_ID_QUERY 0xDD
#define COMMAND_SET_TIME 0xE4
#define COMMAND_GET_TIME 0xE8
#define COMMAND_STORE_SCENE 0xFF
#define COMMAND_LOAD_SCENE 0xEF
#define COMMAND_SET_GROUP 0xD7
