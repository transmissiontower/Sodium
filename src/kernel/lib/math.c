#include "kernel/lib/math.h"
#include "stdint.h"
double fabs(double x) {
    return (x < 0) ? -x : x;
}
double floor(double x) {
    long xi = (long)x;
    return (x < xi) ? xi - 1 : x;
}
double fmod(double x, double y) {
    return x - (int)(x / y) * y;
}
double sqrt(double x) {
    if (x < 0)
        return -1.0;
    if (x == 0)
        return 0;
    double z = x;
    for (int i = 0; i < 10; i++) {
        z = z - (z * z - x) / (2 * z);
    }
    return z;
}
double sin(double x) {
    x = fmod(x, 2 * PI);
    if (x < -PI)
        x += 2 * PI;
    if (x > PI)
        x -= 2 * PI;
    double res = 0;
    double term = x;
    int k = 1;
    for (int i = 1; i <= 10; i++) {
        res += term;
        term *= -1 * x * x / ((2 * k) * (2 * k + 1));
        k++;
    }
    return res;
}
double cos(double x) {
    return sin(x + PI / 2);
}
