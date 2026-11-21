#include "contract.h"

#include <math.h>

float Derivative(float A, float deltaX) {
    return (cos(A + deltaX) - cos(A - deltaX)) / (2 * deltaX);
}

float E(int x) {
    float sum = 1, term = 1;

    for (int i = 1; i <= x; ++i) {
        term = term / i;
        float next = sum + term;

        if (next == sum) {
            break;
        }

        sum = next;
    }

    return sum;
}