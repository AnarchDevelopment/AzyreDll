#pragma once

namespace mc::localcape {

// Installs the local-player cape renderer and texture override once D3D11 is
// available. The engine retains its native cape geometry and transforms.
bool install();
void uninstall();

}
