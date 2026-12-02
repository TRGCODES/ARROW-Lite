#pragma once
#include <stdint.h>

struct Cmd {
  bool valid; const char* why;
  const char* mode; const char* input; const char* sid;
  int l, r; bool estop; bool resetEstop; bool setHome; uint32_t seq; bool hasSeq;
};

enum FbKind : uint8_t { FB_CMD, FB_LINK_LOST, FB_CONNECTED };
struct FbItem { FbKind kind; char* json; };
