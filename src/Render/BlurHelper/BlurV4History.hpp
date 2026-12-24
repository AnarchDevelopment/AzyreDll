#pragma once

#include <d3d11.h>

namespace mc::blur::v4 {
// Raw frame history for the ordered V4 composite.
bool capture(ID3D11ShaderResourceView* source, unsigned int frames);
ID3D11ShaderResourceView* view();
unsigned int count();
unsigned int oldest();
void reset();
void release();
}
