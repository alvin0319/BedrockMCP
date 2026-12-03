#pragma once

#include <chrono>
#include <thread>

template <class Done>
bool wait_until(Done done, std::chrono::seconds timeout)
{
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (done())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    return done();
}
