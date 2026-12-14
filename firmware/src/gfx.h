// The drawing library: TFT_eSPI on the gadget, a small stand-in when the
// screens are rendered on a computer (tools/sim).
#pragma once

#ifdef HOST_SIM
#include "fake_tft.h"
#else
#include <TFT_eSPI.h>
#endif
