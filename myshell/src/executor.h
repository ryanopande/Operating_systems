#ifndef EXECUTOR_H
#define EXECUTOR_H

#include "parser.h"

int execute_pipeline(const Pipeline *pl);

// like execute_pipeline, and also stores in *missing how many commands of the line
// could not be found or executed. the exit status alone cannot show this, because a
// pipeline reports only its last command ("echo a | nosuchcmd | wc -l" ends with 0).
int execute_pipeline_checked(const Pipeline *pl, int *missing);

#endif 
