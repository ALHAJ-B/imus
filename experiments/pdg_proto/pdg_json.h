#ifndef EXPERIMENTS_PDG_PROTO_JSON_H
#define EXPERIMENTS_PDG_PROTO_JSON_H

#include "pdg.h"

#include <stdio.h>

int pdg_write_json(FILE* output, const IR* ir, const PDG* pdg);
int analysis_graphs_write_json(
    FILE* output,
    const IR* ir,
    const CFG* cfg,
    const DFG* dfg,
    const PDG* pdg
);

#endif
