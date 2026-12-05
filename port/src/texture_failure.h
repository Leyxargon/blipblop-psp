#pragma once

#include <array>

namespace PspTexture {
struct Failure {
    std::array<char, 128> surface{};
    std::array<char, 128> texture{};
};

class ObserveAllocation {
public:
    explicit ObserveAllocation(Failure& failure);
    ~ObserveAllocation();
    ObserveAllocation(const ObserveAllocation&) = delete;
    ObserveAllocation& operator=(const ObserveAllocation&) = delete;

private:
    Failure* previous_;
};
}
