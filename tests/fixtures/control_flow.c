int classify_and_accumulate(int *values, int length, int threshold) {
    int total = 0;

    for (int i = 0; i < length; i++) {
        int current = values[i];

        if (current > threshold) {
            total += current;
        } else if (current < 0) {
            continue;
        } else {
            total += 1;
        }
    }

    return total;
}
