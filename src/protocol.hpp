#ifndef PROTOCOL_HPP
#define PROTOCOL_HPP

#include <iostream>
#include <mutex>
#include <string>

inline void send_uci(const std::string &line) {
    static std::mutex output_mutex;
    std::lock_guard<std::mutex> lock(output_mutex);
    std::cout << line << std::endl;
}

#endif
