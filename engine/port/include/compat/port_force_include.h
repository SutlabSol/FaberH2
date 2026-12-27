#ifndef __OPENH2_PORT_FORCE_INCLUDE_H__
#define __OPENH2_PORT_FORCE_INCLUDE_H__
#pragma once

/* VC 7.1 <math.h> exposed float/double overloads of abs(); MSVC 14.44 requires <cmath>. */
#ifdef __cplusplus
#include <cmath>
using std::abs;
#endif

#endif
