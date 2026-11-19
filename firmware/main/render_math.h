#pragma once

// Projection and lighting operate on finite values.
static inline float render_min(float a, float b) { return a < b ? a : b; }
static inline float render_max(float a, float b) { return a > b ? a : b; }
