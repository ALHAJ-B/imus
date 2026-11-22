int global_count = 10;

int add(int a, int b) {
    int result = a + b;
    return result;
}

void reset(void) {
    global_count = 0;
}
