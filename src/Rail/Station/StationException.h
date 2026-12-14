#pragma once
#include <exception>

namespace Rail
{
    class StationException : public std::exception
    {
    public:
        unsigned int StationID;

        StationException(int stationID) : StationID(stationID)
        {
        }
    };
}
