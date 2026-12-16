void test_blocks(int n) {
    if (n > 0) {
        n--;
        n--;
    } else {
        n++;
    }

    n = 0;
}

int dispatch_and_loop(int mode, int limit) {
    int acc = 0;

    while (acc < limit) {
        acc++;
        if (acc == 4) {
            break;
        }
    }

    do {
        acc += 2;
    } while (acc < 10);

    for (; acc < 20; ) {
        acc += 5;
    }

    switch (mode) {
        case 1:
        case 2:
            acc += 10;
            break;
        default:
            goto fail_cleanup;
    }

    return acc;

fail_cleanup:
    acc = -1;
    return acc;
}
