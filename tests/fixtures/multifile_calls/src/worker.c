#include "../include/api.h"

int g_job_counter = 0;

static int helper(int x);

static int worker_private_only(int x) {
    return x - 1;
}

int compute_work(int input) {
    Payload p;
    p.signed_val = helper(input);
    g_job_counter += 1;
    return worker_private_only(p.signed_val);
}

static int helper(int x) {
    return x * 2;
}
