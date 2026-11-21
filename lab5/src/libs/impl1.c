#include "contract.h"

#include <math.h>

float Derivative(float A, float deltaX) {
    return (cos(A + deltaX) - cos(A)) / deltaX;
}

float E(int x) {
    return pow(1.0 + 1.0 / x, x);
}