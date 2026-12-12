#ifndef MULTIFILE_CALLS_API_H
#define MULTIFILE_CALLS_API_H

typedef int WorkUnit;

typedef union {
    int signed_val;
    unsigned int unsigned_val;
} Payload;

extern int g_job_counter;

WorkUnit compute_work(WorkUnit input);

/* Declared in header but intentionally left undefined across all TUs */
void external_audit_log(WorkUnit status);

#endif /* MULTIFILE_CALLS_API_H */
