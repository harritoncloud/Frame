#pragma once
#include "common.h"
#include <d3d11_4.h>
#include <dxgi1_6.h>

// A device on a graphics card for work that has to be done in time: what it asks for goes before the game in front.
// Where Windows does not allow that, it is done as soon as the game leaves room.
ComPtr<ID3D11Device> makeDevice(IDXGIAdapter* adapter, ComPtr<ID3D11DeviceContext>& context);
