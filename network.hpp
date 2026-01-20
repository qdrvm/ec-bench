#pragma once

#include "inetwork.hpp"
#include "instance_context.hpp"
#include "logger.hpp"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <stdexcept>
#include <cstring>
#include <atomic>
#include <map>
#include <thread>

class Network : public INetwork {
public:
    static std::shared_ptr<INetwork> create(const InstanceContext& context) {
        if (context.current_index >= context.nodes.size()) {
            throw std::runtime_error("Index out of bounds in Network::create");
        }
        
        return std::make_shared<Network>(context);
    }
    
    Network(const InstanceContext& context) 
        : context_(context)
        , ip_(context.nodes[context.current_index].ip)
        , port_(context.nodes[context.current_index].port)
        , socket_fd_(-1)
        , stop_flag_(false) {
        initialize_socket();
        build_address_cache();
    }
    
    ~Network() {
        stop_flag_ = true;
        if (socket_fd_ >= 0) {
            close(socket_fd_);
        }
    }
    
    Network(const Network&) = delete;
    Network& operator=(const Network&) = delete;
    
    ReadTask read() override {
        return read_impl();
    }
    
    bool write(size_t node_index, const std::vector<uint8_t>& data) override {
        if (node_index >= context_.nodes.size()) {
            return false;
        }
        
        auto it = address_cache_.find(node_index);
        if (it == address_cache_.end()) {
            return false;
        }
        
        const auto& addr = it->second;
        
        // On EAGAIN make several attempts with microsecond delay
        for (int retry = 0; retry < 50; ++retry) {
            ssize_t sent = sendto(
                socket_fd_,
                data.data(),
                data.size(),
                0,
                reinterpret_cast<const struct sockaddr*>(&addr),
                sizeof(addr)
            );
            
            if (sent >= 0 && static_cast<size_t>(sent) == data.size()) {
                return true;
            }
            
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                struct timespec ts = {0, 1000};  // 1 микросекунда
                nanosleep(&ts, nullptr);
                continue;
            }
            
            return false;
        }
        
        return false;
    }
    
private:
    void initialize_socket() {
        // Create UDP socket
        socket_fd_ = socket(AF_INET, SOCK_DGRAM, 0);
        if (socket_fd_ < 0) {
            throw std::runtime_error("Failed to create UDP socket: " + std::string(strerror(errno)));
        }
        
        // Make socket non-blocking
        int flags = fcntl(socket_fd_, F_GETFL, 0);
        if (flags < 0) {
            close(socket_fd_);
            throw std::runtime_error("Failed to get socket flags: " + std::string(strerror(errno)));
        }
        
        if (fcntl(socket_fd_, F_SETFL, flags | O_NONBLOCK) < 0) {
            close(socket_fd_);
            throw std::runtime_error("Failed to set socket non-blocking: " + std::string(strerror(errno)));
        }
        
        // Configure address for binding
        struct sockaddr_in addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port_);
        
        if (inet_pton(AF_INET, ip_.c_str(), &addr.sin_addr) <= 0) {
            close(socket_fd_);
            throw std::runtime_error("Invalid IP address: " + ip_);
        }
        
        // Bind socket to address
        if (bind(socket_fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
            close(socket_fd_);
            throw std::runtime_error("Failed to bind socket: " + std::string(strerror(errno)));
        }
        
        // Increase socket buffers
        int send_buffer_size = 8 * 1024 * 1024;
        int recv_buffer_size = 8 * 1024 * 1024;
        
        setsockopt(socket_fd_, SOL_SOCKET, SO_SNDBUF, &send_buffer_size, sizeof(send_buffer_size));
        setsockopt(socket_fd_, SOL_SOCKET, SO_RCVBUF, &recv_buffer_size, sizeof(recv_buffer_size));
    }
    
    void build_address_cache() {
        for (size_t i = 0; i < context_.nodes.size(); ++i) {
            const auto& node = context_.nodes[i];
            
            struct sockaddr_in addr;
            std::memset(&addr, 0, sizeof(addr));
            addr.sin_family = AF_INET;
            addr.sin_port = htons(node.port);
            
            if (inet_pton(AF_INET, node.ip.c_str(), &addr.sin_addr) <= 0) {
                continue;
            }
            
            address_cache_[i] = addr;
            
            uint64_t addr_key = make_addr_key(addr);
            reverse_address_map_[addr_key] = i;
        }
    }
    
    static uint64_t make_addr_key(const struct sockaddr_in& addr) {
        return (static_cast<uint64_t>(addr.sin_addr.s_addr) << 16) | 
               static_cast<uint64_t>(ntohs(addr.sin_port));
    }
    
    std::optional<size_t> find_sender_index(const struct sockaddr_in& addr) const {
        uint64_t addr_key = make_addr_key(addr);
        auto it = reverse_address_map_.find(addr_key);
        if (it != reverse_address_map_.end()) {
            return it->second;
        }
        return std::nullopt;
    }
    
    ReadTask read_impl() {
        struct ReadAwaiter {
            Network* network_;
            std::vector<uint8_t> buffer_;
            NetworkReadResult result_;
            bool has_result_ = false;
            
            ReadAwaiter(Network* net) : network_(net), buffer_(65507) {}
            
            bool await_ready() noexcept {
                // Try to read immediately
                return try_read();
            }
            
            bool try_read() {
                struct sockaddr_in client_addr;
                socklen_t client_len = sizeof(client_addr);
                
                ssize_t bytes_received = recvfrom(
                    network_->socket_fd_,
                    buffer_.data(),
                    buffer_.size(),
                    0,
                    reinterpret_cast<struct sockaddr*>(&client_addr),
                    &client_len
                );
                
                if (bytes_received > 0) {
                    result_.data.resize(bytes_received);
                    std::memcpy(result_.data.data(), buffer_.data(), bytes_received);
                    result_.sender_index = network_->find_sender_index(client_addr);
                    has_result_ = true;
                    return true;
                }
                
                return false;
            }
            
            void await_suspend(std::coroutine_handle<> h) {
                // Start thread for waiting data with poll()
                // This thread uses blocking poll(), not polling
                std::thread([this, h]() {
                    Logger::log("Node ", network_->context_.current_index, 
                               ": waiting for network data (poll)");
                    
                    struct pollfd pfd;
                    pfd.fd = network_->socket_fd_;
                    pfd.events = POLLIN;
                    
                    // Blocking poll - wait for data (1 second timeout for Shadow)
                    while (!network_->stop_flag_.load()) {
                        int ret = poll(&pfd, 1, 1000);  // 1 second timeout
                        
                        if (ret > 0 && (pfd.revents & POLLIN)) {
                            // Data available, read it
                            if (try_read()) {
                                break;
                            }
                        } else if (ret < 0 && errno != EINTR) {
                            break;
                        }
                        // On timeout continue waiting
                    }
                    
                    h.resume();
                }).detach();  // TODO: for full Shadow compatibility need joinable thread
            }
            
            NetworkReadResult await_resume() {
                if (has_result_) {
                    return std::move(result_);
                }
                throw std::runtime_error("No data received");
            }
        };
        
        ReadAwaiter awaiter(this);
        auto result = co_await awaiter;
        co_return result;
    }
    
    InstanceContext context_;
    std::string ip_;
    int port_;
    int socket_fd_;
    std::atomic<bool> stop_flag_;
    std::map<size_t, struct sockaddr_in> address_cache_;
    std::map<uint64_t, size_t> reverse_address_map_;
};
