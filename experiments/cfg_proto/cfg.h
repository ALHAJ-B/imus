#ifndef CFG_H
#define CFG_H

#include <stdint.h>
#include <stddef.h>

typedef enum {
  EDGE_UNDEFINED,
  EDGE_TRUE,
  EDGE_FALSE,
  EDGE_UNCONDITIONAL,
  EDGE_SWITCH_CASE, // trnasfers to a particular case in a switch statement
  EDGE_SWTICH_DEFAULT, // the default case of a switch statement 
  EDGE_BACK_EDGE, // returns to an earlier block/node, used commonly in a loop
  EDGE_EXCEPTION, // transfers control to an exception handler
  EDGE_INDIRECT_BRANCH, // transfers to a destination determined indirectly
  EDGE_CALL,  // transfers control to a called function 
  EDGE_RETURN // transfers control back to the caller

} EdgeType;

typedef enum {
  ABSTRACTION_SOURCE,
  ABSTRACTION_IR,
  ABSTRACTION_MACHINE
  // ...
} AbstractionLevel;

typedef struct BasicBlock BasicBlock;
typedef uint32_t BasicBlockID;
typedef uint32_t CfgID;
typedef uint32_t CFGEdgeID;

typedef struct {
  CFGEdgeID ID;
  BasicBlockID source;
  BasicBlockID target;
 // EntityID condition/ expression ?
  EdgeType type;

} CFGEdge;


struct BasicBlock{
  BasicBlockID ID;
  char** instructions;
  size_t instruction_count;
  CFGEdge* incoming_edges;
  CFGEdge* outgoing_edges;

};

typedef struct {
  CfgID ID;
  // IREntityID functionID; // associated IR function
  AbstractionLevel abstraction; // source, IR, machine, etc 

  BasicBlock* blocks; // basic block array
  size_t block_count; 

  CFGEdge* edges; // CFG edge array
  size_t edge_count;

  BasicBlockID entry_block;
  BasicBlockID exit_blocks;

  
} CFG;
#endif
