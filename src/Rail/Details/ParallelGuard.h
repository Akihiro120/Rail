#pragma once

namespace Rail::Detail
{
    inline thread_local bool t_InParallelLoop = false;

    struct ParallelGuard
    {
        ParallelGuard()
        {
            t_InParallelLoop = true;
        }

        ~ParallelGuard()
        {
            t_InParallelLoop = false;
        }
    };
}
