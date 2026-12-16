void compute(int *a, int *b, int n) {
    for (int i = 1; i < n; i++) {
        a[i] = b[i] + 5;
        b[i + 1] = a[i] * 2;
    }
}
