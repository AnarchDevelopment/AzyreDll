#pragma once

struct ID3D11Device;

namespace mc::windows_cursor {
void draw(ID3D11Device* device);
void shutdown();
}
