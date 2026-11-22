#include <stdio.h>

struct Point {
    int x;
    int y;
};

int add(int a, int b) {
    return a + b;
}

int main(void) {
    struct Point p = { 10, 20 };
    int sum = add(p.x, p.y);
    printf("Sum: %d\n", sum);
    return 0;
}
