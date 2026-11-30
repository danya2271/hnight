#include "hnight/core.hpp"
#include <chrono>
#include <stdexcept>
#include <thread>

int main() {
    return hnight::tui({}, "/tmp/hnight-tui-tests-unused.conf", [](const std::string& id, bool) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        if (id == "tcp-fastopen") throw std::runtime_error("Смоделированная ошибка; система не менялась.");
        return "Смоделированное применение: " + id + ". Система не менялась.";
    });
}
