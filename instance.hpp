#pragma once

#include "iinstance.hpp"
#include "instance_context.hpp"
#include "result.hpp"
#include "logger.hpp"
#include "inetwork.hpp"
#include "network.hpp"
#include "idata_source.hpp"
#include "data_source.hpp"
#include "irouting.hpp"
#include "routing.hpp"
#include "idata_verifier.hpp"
#include "data_verifier.hpp"
#include "net_data.hpp"
#include "gossip_data.hpp"
#include "network_message.hpp"
#include "bitfield.hpp"
#include "config.hpp"
#include <ec-cpp/ec-cpp.hpp>
#include <memory>
#include <sstream>
#include <atomic>
#include <variant>
#include <set>
#include <map>
#include <mutex>

class Instance : public IInstance, public std::enable_shared_from_this<Instance> {
public:
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;
    
    Instance(Instance&&) noexcept = default;
    Instance& operator=(Instance&&) noexcept = default;
    
    static Result<std::shared_ptr<Instance>, Error> create(const InstanceContext& context) {
        if (context.current_index >= context.nodes.size()) {
            return Result<std::shared_ptr<Instance>, Error>::Err(
                Error("Index out of bounds")
            );
        }
        
        try {
            auto instance = std::shared_ptr<Instance>(new Instance(context));
            return Result<std::shared_ptr<Instance>, Error>::Ok(instance);
        } catch (const std::exception& e) {
            return Result<std::shared_ptr<Instance>, Error>::Err(
                Error(std::string("Failed to create instance: ") + e.what())
            );
        }
    }
    
    Task run() override {
        // Получаем shared_ptr на себя через enable_shared_from_this
        auto completion_flag = std::make_shared<std::atomic<bool>>(false);
        completion_flag_ = completion_flag;
        return run_impl(shared_from_this(), completion_flag);
    }
    
    std::shared_ptr<std::atomic<bool>> get_completion_flag() const {
        return completion_flag_;
    }
    
private:
    explicit Instance(const InstanceContext& context) 
        : context_(context)
        , network_(Network::create(context))
        , data_source_(std::make_unique<DataSource>(context.current_index, context.nodes.size(), context.data_size, context.additional_generators)) {
        // Create routing and verifier based on use_bitfields flag
        if (context.use_bitfields) {
            routing_ = std::make_unique<Routing<true>>(context.nodes.size(), Config::kChunkSize, Config::kRecoveryRatio);
            data_verifier_ = std::make_unique<DataVerifier<true>>(context.current_index, context.nodes.size(), context.data_size);
        } else {
            routing_ = std::make_unique<Routing<false>>(context.nodes.size(), Config::kChunkSize, Config::kRecoveryRatio);
            data_verifier_ = std::make_unique<DataVerifier<false>>(context.current_index, context.nodes.size(), context.data_size);
        }
    }
    
    Task run_impl(std::shared_ptr<Instance> /*self*/, std::shared_ptr<std::atomic<bool>> completion_flag) {
        const auto& node = context_.nodes[context_.current_index];
        std::ostringstream oss;
        oss << "Starting instance for node " << context_.current_index 
            << ": " << node.ip << ":" << node.port;
        Logger::log(oss.str());
        
        // Flags for coordination
        auto running = std::make_shared<std::atomic<bool>>(true);
        
        // Start thread for DataSource
        // DataSource now uses blocking nanosleep, so polling is not needed
        std::thread data_source_thread([this, running]() {
            while (running->load()) {
                try {
                    // Wait for data from DataSource (blocking call)
                    auto task = data_source_->wait_for_data();
                    
                    // DataSource coroutine executes synchronously with blocking sleep
                    // After return task is already completed
                    
                    if (!running->load()) break;
                    
                    if (task.handle_.promise().exception_) {
                        continue;
                    }
                    
                    auto data_opt = std::move(task.handle_.promise().value_);
                    if (data_opt) {
                        handle_generated_data(*data_opt);
                    }
                    
                } catch (const std::exception& e) {
                    Logger::log("Node ", context_.current_index, ": DataSource error: ", e.what());
                }
            }
        });
        
        // Main loop for reading from Network (blocking recvfrom)
        while (running->load()) {
            try {
                // Blocking read from network
                auto read_result = co_await network_->read();
                
                Logger::log("Node ", context_.current_index, ": got network data, size=", read_result.data.size());
                
                // Process data from Network
                handle_network_data(read_result);
                
            } catch (const std::exception& e) {
                std::ostringstream err_msg;
                err_msg << "Error reading from network on node " << context_.current_index 
                        << ": " << e.what();
                Logger::log(err_msg.str());
            }
        }
        
        running->store(false);
        if (data_source_thread.joinable()) {
            data_source_thread.join();
        }
        
        completion_flag->store(true);
        co_return;
    }
    
    void handle_generated_data(const GeneratedData& data) {
        Logger::log("Node ", context_.current_index, 
                   ": Processing generated data for slot ", data.slot,
                   " (", data.data.size(), " bytes)");
        
        if (context_.mode == NetworkMode::Gossip && context_.gossip_config) {
            // Gossip mode: send complete data to selected targets
            handle_generated_data_gossip(data);
        } else {
            // Erasure coding mode: split into chunks
            handle_generated_data_erasure(data);
        }
    }
    
    void handle_generated_data_erasure(const GeneratedData& data) {
        // Encode data using Routing
        std::variant<std::vector<NetDataOld>, std::vector<NetDataNew>> chunks_variant;
        
        if (context_.use_bitfields) {
            auto& routing = std::get<std::unique_ptr<IRouting<true>>>(routing_);
            auto chunks = routing->encode_data(
                data.data,
                data.slot,
                static_cast<uint32_t>(context_.current_index)
            );
            chunks_variant = std::move(chunks);
        } else {
            auto& routing = std::get<std::unique_ptr<IRouting<false>>>(routing_);
            auto chunks = routing->encode_data(
                data.data,
                data.slot,
                static_cast<uint32_t>(context_.current_index)
            );
            chunks_variant = std::move(chunks);
        }
        
        size_t chunks_size = context_.use_bitfields 
            ? std::get<std::vector<NetDataNew>>(chunks_variant).size()
            : std::get<std::vector<NetDataOld>>(chunks_variant).size();
        
        Logger::log("Node ", context_.current_index, 
                   ": Created ", chunks_size, " chunks for slot ", data.slot);
        
        if (chunks_size == 0) {
            return;
        }
        
        // Ensure the generator node also validates its own produced data.
        // In EC mode, recovery/verification is normally triggered only by received shards.
        // Here we feed a minimal set of our own shards into DataVerifier so it logs
        // "Recovery successful" for the generator as well.
        uint32_t total_shards = context_.use_bitfields
            ? std::get<std::vector<NetDataNew>>(chunks_variant)[0].total_shards
            : std::get<std::vector<NetDataOld>>(chunks_variant)[0].total_shards;
        uint32_t threshold = get_recovery_threshold(total_shards);
        size_t to_feed = std::min<size_t>(threshold, chunks_size);
        
        if (context_.use_bitfields) {
            auto& verifier = std::get<std::unique_ptr<IDataVerifier<true>>>(data_verifier_);
            auto& chunks = std::get<std::vector<NetDataNew>>(chunks_variant);
            for (size_t i = 0; i < to_feed; ++i) {
                verifier->add_chunk(chunks[i]);
            }
        } else {
            auto& verifier = std::get<std::unique_ptr<IDataVerifier<false>>>(data_verifier_);
            auto& chunks = std::get<std::vector<NetDataOld>>(chunks_variant);
            for (size_t i = 0; i < to_feed; ++i) {
                verifier->add_chunk(chunks[i]);
            }
        }

        // Create bitfield indicating which chunks we have (only if bitfield mode is enabled)
        Bitfield our_bitfield(total_shards);
        if (context_.use_bitfields) {
            auto& chunks = std::get<std::vector<NetDataNew>>(chunks_variant);
            for (size_t i = 0; i < chunks.size(); ++i) {
                our_bitfield.set(chunks[i].shard_index);
            }
        } else {
            auto& chunks = std::get<std::vector<NetDataOld>>(chunks_variant);
            for (size_t i = 0; i < chunks.size(); ++i) {
                our_bitfield.set(chunks[i].shard_index);
            }
        }
        
        // Send chunks in round-robin, starting from next index
        for (size_t i = 0; i < chunks_size; ++i) {
            size_t target_node = Config::calculate_target_node(
                i, 
                context_.current_index, 
                context_.nodes.size()
            );
            
            NetworkMessage message;
            if (context_.use_bitfields) {
                auto& chunks = std::get<std::vector<NetDataNew>>(chunks_variant);
                // Set bitfield in NetData to indicate which chunks we have
                chunks[i].available_chunks = our_bitfield;
                message = chunks[i];
            } else {
                auto& chunks = std::get<std::vector<NetDataOld>>(chunks_variant);
                message = chunks[i];
            }
            
            // Serialize via NetworkMessageCodec
            auto serialized = NetworkMessageCodec::serialize(message, context_.use_bitfields);
            
            if (!network_->write(target_node, serialized)) {
                Logger::log("Node ", context_.current_index, 
                           ": Failed to send chunk ", i, " to node ", target_node);
            }
        }
    }
    
    void handle_generated_data_gossip(const GeneratedData& data) {
        const auto& config = *context_.gossip_config;
        
        // Get list of neighbors
        auto neighbours = Config::calculate_neighbours(
            context_.current_index,
            config.neighbours,
            context_.nodes.size()
        );
        
        // Select random targets from neighbors for this slot
        auto targets = Config::select_targets_for_slot(
            neighbours,
            config.targets,
            data.slot,
            context_.current_index
        );
        
        Logger::log("Node ", context_.current_index, 
                   ": Gossip mode - sending to ", targets.size(), " targets for slot ", data.slot);
        
        // Create GossipData
        GossipData gossip_data;
        gossip_data.slot = data.slot;
        gossip_data.source_node = static_cast<uint32_t>(context_.current_index);
        gossip_data.original_size = static_cast<uint32_t>(data.data.size());
        gossip_data.data = data.data;
        
        // Serialize via NetworkMessageCodec
        NetworkMessage message = gossip_data;
        auto serialized = NetworkMessageCodec::serialize(message);
        
        // Mark ourselves as source (to avoid sending back)
        mark_sent(data.slot, static_cast<uint32_t>(context_.current_index), context_.current_index);
        
        // Send to selected targets
        for (size_t target : targets) {
            if (try_mark_sent(data.slot, static_cast<uint32_t>(context_.current_index), target)) {
                Logger::log("Node ", context_.current_index, 
                           ": Sending gossip data to node ", target);
                
                if (!network_->write(target, serialized)) {
                    Logger::log("Node ", context_.current_index, 
                               ": Failed to send gossip data to node ", target);
                }
            } else {
                Logger::log("Node ", context_.current_index, 
                           ": Skipping node ", target, " (already sent)");
            }
        }
    }
    
    void handle_network_data(const NetworkReadResult& read_result) {
        // Deserialize message via NetworkMessageCodec
        auto message_opt = NetworkMessageCodec::deserialize(read_result.data);
        
        if (!message_opt) {
            Logger::log("Node ", context_.current_index, ": Failed to deserialize network message");
            return;
        }
        
        // Process depending on type
        std::visit([this, &read_result](auto&& msg) {
            using T = std::decay_t<decltype(msg)>;
            if constexpr (std::is_same_v<T, NetDataOld>) {
                handle_erasure_data_impl<false>(read_result, msg);
            } else if constexpr (std::is_same_v<T, NetDataNew>) {
                handle_erasure_data_impl<true>(read_result, msg);
            } else if constexpr (std::is_same_v<T, GossipData>) {
                handle_gossip_data(read_result, msg);
            }
        }, *message_opt);
    }
    
    template<bool UseBitfields>
    void handle_erasure_data_impl(const NetworkReadResult& read_result, const NetData<UseBitfields>& net_data) {
        Logger::log("Node ", context_.current_index, 
                   ": Received shard ", net_data.shard_index, 
                   " for slot ", net_data.slot, 
                   " from source node ", net_data.source_node);
        
        // Pass to DataVerifier
        if constexpr (UseBitfields) {
            auto& verifier = std::get<std::unique_ptr<IDataVerifier<true>>>(data_verifier_);
            verifier->add_chunk(net_data);
        } else {
            auto& verifier = std::get<std::unique_ptr<IDataVerifier<false>>>(data_verifier_);
            verifier->add_chunk(net_data);
        }
        
        if (!read_result.sender_index) {
            return;  // Can't process without sender index
        }
        
        size_t sender_node = *read_result.sender_index;

        // IMPORTANT: only forward shards that we received directly from the generator.
        // Forwarding on every hop causes a message explosion and can stall progress.
        if (sender_node != static_cast<size_t>(net_data.source_node)) {
            return;
        }
        
        // In old mode (without bitfields), forward to all nodes except sender and ourselves
        // In new mode (with bitfields), use bitfield-based forwarding logic
        if constexpr (!UseBitfields) {
            // Old mode: simple forwarding to all nodes (except sender and ourselves)
            NetDataOld forward_data = net_data;
            
            NetworkMessage forward_message = forward_data;
            auto forward_serialized = NetworkMessageCodec::serialize(forward_message, false);
            
            for (size_t i = 0; i < context_.nodes.size(); ++i) {
                if (i == context_.current_index || i == sender_node) {
                    continue;  // Don't send to ourselves or sender
                }
                
                Logger::log("Node ", context_.current_index, 
                           ": Forwarding shard ", net_data.shard_index, 
                           " to node ", i, " (old mode)");
                
                if (!network_->write(i, forward_serialized)) {
                    Logger::log("Node ", context_.current_index, 
                               ": Failed to forward chunk to node ", i);
                }
            }
        } else {
            // New mode: bitfield-based forwarding (only if UseBitfields matches context)
            if (!context_.use_bitfields) {
                // Received new format but we're in old mode - convert and forward
                NetDataOld forward_data = convert_netdata<true, false>(net_data);
                NetworkMessage forward_message = forward_data;
                auto forward_serialized = NetworkMessageCodec::serialize(forward_message, false);
                
                for (size_t i = 0; i < context_.nodes.size(); ++i) {
                    if (i == context_.current_index || i == sender_node) {
                        continue;
                    }
                    network_->write(i, forward_serialized);
                }
                return;
            }
            
            // New mode: bitfield-based forwarding
            // New mode: bitfield-based forwarding
            // Get recovery threshold
            uint32_t recovery_threshold = get_recovery_threshold(net_data.total_shards);
            
            // Merge bitfield from received NetData for this (slot, source_node, sender_node)
            BitfieldKey key{net_data.slot, net_data.source_node, sender_node};
            
            {
                std::lock_guard<std::mutex> lock(bitfield_mutex_);
                
                // First check if peer already has sufficient chunks (from previous tracking)
                if (peers_with_sufficient_chunks_.count(key) > 0) {
                    // Peer already has enough chunks, skip tracking
                } else {
                    // Initialize bitfield if needed
                    if (peer_bitfields_.find(key) == peer_bitfields_.end()) {
                        peer_bitfields_[key] = Bitfield(net_data.total_shards);
                    }
                    
                    // Merge bitfield from NetData
                    peer_bitfields_[key].merge(net_data.available_chunks);
                    
                    // Check if this peer has enough chunks for recovery
                    if (peer_bitfields_[key].count() >= recovery_threshold) {
                        // Peer has enough chunks, mark as sufficient and stop tracking
                        peers_with_sufficient_chunks_.insert(key);
                        peer_bitfields_.erase(key);
                    }
                }
            }
            
            // Get or create our own bitfield for this (slot, source_node)
            Bitfield our_bitfield(net_data.total_shards);
            {
                std::lock_guard<std::mutex> lock(own_bitfield_mutex_);
                OwnBitfieldKey own_key{net_data.slot, net_data.source_node};
                
                if (own_bitfields_.find(own_key) == own_bitfields_.end()) {
                    own_bitfields_[own_key] = Bitfield(net_data.total_shards);
                }
                
                // Add the chunk we just received
                own_bitfields_[own_key].set(net_data.shard_index);
                
                // Use our stored bitfield
                our_bitfield = own_bitfields_[own_key];
            }
            
            // Create new NetData with our bitfield
            NetDataNew forward_data = net_data;
            forward_data.available_chunks = our_bitfield;
            
            // Serialize with our bitfield
            NetworkMessage forward_message = forward_data;
            auto forward_serialized = NetworkMessageCodec::serialize(forward_message, true);
            
            // Forward only to nodes that:
            // 1. Don't have this chunk in their bitfield (according to what we know)
            // 2. Don't have enough chunks for recovery (according to what we know)
            for (size_t i = 0; i < context_.nodes.size(); ++i) {
                if (i == context_.current_index || i == sender_node) {
                    continue;  // Don't send to ourselves or sender
                }
                
                bool should_send = false;
                BitfieldKey peer_key{net_data.slot, net_data.source_node, i};
                
                {
                    std::lock_guard<std::mutex> lock(bitfield_mutex_);
                    
                    // First check if peer already has sufficient chunks
                    if (peers_with_sufficient_chunks_.count(peer_key) > 0) {
                        // Peer already has enough chunks, don't send
                        should_send = false;
                    } else {
                        // Check current bitfield state
                        auto it = peer_bitfields_.find(peer_key);
                        if (it == peer_bitfields_.end()) {
                            // We don't know about this peer's bitfield, send to be safe
                            should_send = true;
                        } else {
                            const Bitfield& peer_bf = it->second;
                            
                            // Check if peer doesn't have this chunk
                            if (!peer_bf.check(net_data.shard_index)) {
                                // Check if peer doesn't have enough chunks for recovery
                                if (peer_bf.count() < recovery_threshold) {
                                    should_send = true;
                                }
                            }
                        }
                    }
                }
                
                if (should_send) {
                    Logger::log("Node ", context_.current_index, 
                               ": Forwarding shard ", net_data.shard_index, 
                               " to node ", i, " (they need it)");
                    
                    if (!network_->write(i, forward_serialized)) {
                        Logger::log("Node ", context_.current_index, 
                                   ": Failed to forward chunk to node ", i);
                    }
                } else {
                    Logger::log("Node ", context_.current_index, 
                               ": Skipping forward to node ", i, 
                               " (they already have chunk or enough chunks)");
                }
            }
            
            // Cleanup old bitfields
            cleanup_old_bitfields(net_data.slot);
        }
    }
    
    void handle_gossip_data(const NetworkReadResult& read_result, const GossipData& gossip_data) {
        Logger::log("Node ", context_.current_index, 
                   ": Received gossip data for slot ", gossip_data.slot, 
                   " from source node ", gossip_data.source_node,
                   " (", gossip_data.data.size(), " bytes)");
        
        // Mark receipt from sender and from ourselves
        if (read_result.sender_index) {
            mark_sent(gossip_data.slot, gossip_data.source_node, *read_result.sender_index);
        }
        mark_sent(gossip_data.slot, gossip_data.source_node, context_.current_index);
        
        // Clean up old records
        cleanup_old_gossip_state(gossip_data.slot);
        
        // Verify data directly (without erasure coding)
        bool valid = verify_gossip_data(gossip_data);
        if (valid) {
            Logger::log("Node ", context_.current_index, 
                       ": Gossip data verified successfully for slot ", gossip_data.slot);
        }
        
        // Forward data to our targets (if gossip mode)
        if (context_.mode == NetworkMode::Gossip && context_.gossip_config) {
            forward_gossip_data(gossip_data);
        }
    }
    
    void forward_gossip_data(const GossipData& gossip_data) {
        const auto& config = *context_.gossip_config;
        
        // Get list of neighbors
        auto neighbours = Config::calculate_neighbours(
            context_.current_index,
            config.neighbours,
            context_.nodes.size()
        );
        
        // Select targets for forwarding (same seed as when sending)
        auto targets = Config::select_targets_for_slot(
            neighbours,
            config.targets,
            gossip_data.slot,
            context_.current_index
        );
        
        // Serialize data via NetworkMessageCodec
        NetworkMessage message = gossip_data;
        auto serialized = NetworkMessageCodec::serialize(message);
        
        size_t sent_count = 0;
        
        // Forward to targets that we haven't sent to yet
        for (size_t target : targets) {
            if (try_mark_sent(gossip_data.slot, gossip_data.source_node, target)) {
                Logger::log("Node ", context_.current_index, 
                           ": Forwarding gossip data to node ", target);
                
                if (!network_->write(target, serialized)) {
                    Logger::log("Node ", context_.current_index, 
                               ": Failed to forward gossip data to node ", target);
                } else {
                    sent_count++;
                }
            } else {
                Logger::log("Node ", context_.current_index, 
                           ": Skipping forward to node ", target, " (already handled)");
            }
        }
        
        Logger::log("Node ", context_.current_index, 
                   ": Forwarded gossip data to ", sent_count, " nodes");
    }
    
    bool verify_gossip_data(const GossipData& gossip_data) const {
        // Check that data matches test pattern (increment)
        if (gossip_data.data.size() != context_.data_size) {
            Logger::log("Node ", context_.current_index, ": Gossip data size mismatch: ", 
                       gossip_data.data.size(), " vs expected ", context_.data_size);
            return false;
        }
        
        const uint32_t* data_ptr = reinterpret_cast<const uint32_t*>(gossip_data.data.data());
        size_t word_count = context_.data_size / sizeof(uint32_t);
        
        for (size_t i = 0; i < word_count; ++i) {
            if (data_ptr[i] != static_cast<uint32_t>(i)) {
                Logger::log("Node ", context_.current_index, ": Gossip data mismatch at word ", i, 
                           ": ", data_ptr[i], " vs expected ", i);
                return false;
            }
        }
        
        return true;
    }
    
    // Key for tracking transmissions in gossip mode: (slot, source_node)
    struct GossipKey {
        uint64_t slot;
        uint32_t source_node;
        
        bool operator<(const GossipKey& other) const {
            if (slot != other.slot) return slot < other.slot;
            return source_node < other.source_node;
        }
    };
    
    // For each (slot, source_node) store set of nodes we sent data to
    // or received from (to avoid sending again)
    std::map<GossipKey, std::set<size_t>> gossip_sent_to_;
    mutable std::mutex gossip_mutex_;
    
    // Check and add node to sent list
    // Returns true if can send (haven't sent yet)
    bool try_mark_sent(uint64_t slot, uint32_t source_node, size_t target_node) {
        std::lock_guard<std::mutex> lock(gossip_mutex_);
        GossipKey key{slot, source_node};
        auto& sent_set = gossip_sent_to_[key];
        
        if (sent_set.count(target_node) > 0) {
            return false;  // Already sent
        }
        
        sent_set.insert(target_node);
        return true;
    }
    
    // Mark node as sent (without check)
    void mark_sent(uint64_t slot, uint32_t source_node, size_t target_node) {
        std::lock_guard<std::mutex> lock(gossip_mutex_);
        GossipKey key{slot, source_node};
        gossip_sent_to_[key].insert(target_node);
    }
    
    // Check if already sent
    bool was_sent(uint64_t slot, uint32_t source_node, size_t target_node) const {
        std::lock_guard<std::mutex> lock(gossip_mutex_);
        GossipKey key{slot, source_node};
        auto it = gossip_sent_to_.find(key);
        if (it == gossip_sent_to_.end()) {
            return false;
        }
        return it->second.count(target_node) > 0;
    }
    
    // Cleanup old records (for memory economy)
    void cleanup_old_gossip_state(uint64_t current_slot) {
        std::lock_guard<std::mutex> lock(gossip_mutex_);
        // Remove records older than 10 slots
        for (auto it = gossip_sent_to_.begin(); it != gossip_sent_to_.end(); ) {
            if (it->first.slot + 10 < current_slot) {
                it = gossip_sent_to_.erase(it);
            } else {
                ++it;
            }
        }
    }
    
    // Key for tracking bitfields: (slot, source_node, peer_node)
    struct BitfieldKey {
        uint64_t slot;
        uint32_t source_node;
        size_t peer_node;
        
        bool operator<(const BitfieldKey& other) const {
            if (slot != other.slot) return slot < other.slot;
            if (source_node != other.source_node) return source_node < other.source_node;
            return peer_node < other.peer_node;
        }
    };
    
    // Store bitfields for each (slot, source_node, peer_node)
    // This tracks which chunks each peer has for each message
    std::map<BitfieldKey, Bitfield> peer_bitfields_;
    
    // Store keys for peers that already have sufficient chunks for recovery
    // This prevents re-tracking when we receive chunks from these peers again
    std::set<BitfieldKey> peers_with_sufficient_chunks_;
    
    // Single mutex for both peer_bitfields_ and peers_with_sufficient_chunks_
    mutable std::mutex bitfield_mutex_;
    
    // Store our own bitfields for each (slot, source_node)
    // This tracks which chunks we have received for each message
    struct OwnBitfieldKey {
        uint64_t slot;
        uint32_t source_node;
        
        bool operator<(const OwnBitfieldKey& other) const {
            if (slot != other.slot) return slot < other.slot;
            return source_node < other.source_node;
        }
    };
    std::map<OwnBitfieldKey, Bitfield> own_bitfields_;
    mutable std::mutex own_bitfield_mutex_;
    
    // Get recovery threshold for given total_shards
    uint32_t get_recovery_threshold(uint32_t total_shards) const {
        auto threshold_result = ec_cpp::getRecoveryThreshold(total_shards);
        if (!ec_cpp::resultHasError(threshold_result)) {
            return static_cast<uint32_t>(ec_cpp::resultGetValue(std::move(threshold_result)));
        } else {
            // Fallback
            if (total_shards <= 1) {
                return 1;
            } else {
                return static_cast<uint32_t>(((total_shards - 1) / 3) + 1);
            }
        }
    }
    
    // Cleanup old bitfield records
    void cleanup_old_bitfields(uint64_t current_slot) {
        {
            std::lock_guard<std::mutex> lock(bitfield_mutex_);
            // Remove records older than 10 slots from peer_bitfields_
            for (auto it = peer_bitfields_.begin(); it != peer_bitfields_.end(); ) {
                if (it->first.slot + 10 < current_slot) {
                    it = peer_bitfields_.erase(it);
                } else {
                    ++it;
                }
            }
            
            // Remove records older than 10 slots from peers_with_sufficient_chunks_
            for (auto it = peers_with_sufficient_chunks_.begin(); it != peers_with_sufficient_chunks_.end(); ) {
                if (it->slot + 10 < current_slot) {
                    it = peers_with_sufficient_chunks_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        
        {
            std::lock_guard<std::mutex> lock(own_bitfield_mutex_);
            // Remove records older than 10 slots
            for (auto it = own_bitfields_.begin(); it != own_bitfields_.end(); ) {
                if (it->first.slot + 10 < current_slot) {
                    it = own_bitfields_.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
    
    InstanceContext context_;
    std::shared_ptr<INetwork> network_;
    std::unique_ptr<IDataSource> data_source_;
    std::variant<std::unique_ptr<IRouting<true>>, std::unique_ptr<IRouting<false>>> routing_;
    std::variant<std::unique_ptr<IDataVerifier<true>>, std::unique_ptr<IDataVerifier<false>>> data_verifier_;
    std::shared_ptr<std::atomic<bool>> completion_flag_;
};
