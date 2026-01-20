# EC UDP Prototype

A C++23 network application prototype with coroutines for simulating a distributed network with erasure coding.

## Description

The application simulates a network of nodes that:
1. Generate data (256KB) at specific time slots
2. Split data into chunks using erasure coding (Reed-Solomon)
3. Send chunks to other nodes via UDP
4. Forward chunks to remaining nodes upon receipt
5. Reconstruct original data from a minimal set of chunks (1/3 of the total)

## Operating Modes

### 1. Erasure Coding Mode (default)

Data is split into chunks using Reed-Solomon encoding. Each chunk is sent to a specific node in round-robin fashion. 1/3 of chunks are sufficient for reconstruction.

### 2. Gossip Mode (without Erasure Coding)

Enabled with parameters `--neighbours N --targets M`. Data is transmitted in full without splitting into chunks:
- **neighbours** - number of neighbors (next N nodes in round-robin)
- **targets** - number of nodes from neighbors to send to (M < N)

At the beginning of each round, a node selects random M nodes from N neighbors. Data is sent only to selected targets. Each recipient also forwards data to its targets. The system remembers who already received data to avoid duplication.

## Components

### Core Classes

- **Instance** - represents a network node, coordinates all components
- **Network** - UDP server with asynchronous reading via epoll and coroutines
- **DataSource** - asynchronous data generator based on time slots
- **Routing** - data encoding with erasure coding
- **DataVerifier** - data reconstruction and verification, statistics

### Supporting Components

- **ErasureCoding** - implementation of Reed-Solomon encoding over GF(2^8)
- **NetData** - structure for transmitting chunks over the network (EC mode)
- **GossipData** - structure for transmitting complete data (Gossip mode)
- **NetworkMessageCodec** - unified codec for message serialization/deserialization
- **NetworkMessage** - variant for NetData and GossipData
- **MessageType** - enum for message types (ErasureCoded, Gossip)
- **Config** - configuration parameters and functions for both modes

## Build

```bash
mkdir build && cd build
cmake ..
make -j4
```

## Usage

### Simulation Mode with Erasure Coding (all nodes in one process)

```bash
./ec_udp_prototype <path_to_config.json>
```

### Single Node Mode with Erasure Coding (for real network)

```bash
./ec_udp_prototype <path_to_config.json> <node_index>
```

### Simulation Mode with Gossip (without Erasure Coding)

```bash
# All nodes in one process, gossip mode
./ec_udp_prototype config.json --neighbours 3 --targets 2

# Single node in gossip mode
./ec_udp_prototype config.json 0 --neighbours 3 --targets 2
```

### Command Line Parameters

| Parameter | Description | Constraints |
|----------|----------|-------------|
| `<config.json>` | Path to JSON file with node list | - |
| `<node_index>` | Node index (optional, if not specified - simulation of all nodes) | - |
| `--neighbours N` | Enable gossip mode with N neighbors | `0 < N <= node_count - 1` |
| `--targets M` | Number of targets for sending | `M < N` (required with --neighbours) |

**Important**: number of neighbors (`--neighbours`) cannot be greater than or equal to the number of nodes in the network, otherwise the node will be included in its own neighbor list, leading to incorrect behavior.

### Configuration Format

```json
[
    {"ip": "127.0.0.1", "port": 8080},
    {"ip": "127.0.0.1", "port": 8081},
    {"ip": "127.0.0.1", "port": 8082}
]
```

## Running Tests

```bash
./ec_udp_prototype_tests
```

Or via CTest:

```bash
ctest --output-on-failure
```

## Network Message Architecture

The application uses a unified approach for serialization/deserialization of all message types:

### Message Format

```
[MessageType:1 byte][Payload:variable]
```

- **MessageType** (1 byte):
  - `0x01` - ErasureCoded (NetData)
  - `0x02` - Gossip (GossipData)

### NetworkMessageCodec

Unified codec for message handling:

```cpp
// Serialization
NetworkMessage message = net_data;  // or gossip_data
auto serialized = NetworkMessageCodec::serialize(message);

// Deserialization
auto message_opt = NetworkMessageCodec::deserialize(data);
if (message_opt) {
    std::visit([](auto&& msg) {
        // Handle msg (NetData or GossipData)
    }, *message_opt);
}

// Type checking
bool is_ec = NetworkMessageCodec::is_erasure_coded(data);
bool is_gossip = NetworkMessageCodec::is_gossip(data);
```

### Payload Structure

**NetData (ErasureCoded):**
```
[type:1][slot:8][source_node:4][chunk_index:4][total_chunks:4]
[data_chunks:4][original_size:4][chunk_size:4][chunk_data:variable]
```

**GossipData:**
```
[type:1][slot:8][source_node:4][original_size:4][data_size:4][data:variable]
```

### Approach Benefits

1. **Type safety** - using `std::variant` instead of magic numbers
2. **Extensibility** - easy to add new message types
3. **Uniformity** - one codec for all message types
4. **Explicitness** - message type always in first byte
5. **Code cleanliness** - no magic constants in data structures

## Algorithm

### Data Generation (DataSource)

1. Current slot is calculated: `S = T / D`, where T - timestamp in ms, D - slot duration (1 sec)
2. Generator is determined: `R = S % N`, where N - number of nodes
3. Nodes with indices `[R, R+K]` (modulo N) generate data
4. Test data is generated: 256KB of 4-byte increment words (0, 1, 2, ...)

### Encoding (Routing + ErasureCoding)

1. Data is split into chunks (~1200 bytes for MTU)
2. Reed-Solomon encoding is applied with 1:3 ratio
3. `N` data chunks + `2N` parity chunks are created

### Distribution

Chunks are sent in round-robin starting from the next index:
- Node 5 with 4 chunks sends: chunk 0 → node 6, chunk 1 → node 7, chunk 2 → node 0, chunk 3 → node 1

### Forwarding

Upon receiving NetData from the creator node, data is forwarded to all other nodes (except itself and the source).

### Recovery (DataVerifier)

1. Accumulation of chunks by key (slot, source_node)
2. Upon reaching minimum count (1/3) - recovery attempt
3. Verification of recovered data (increment check)
4. Statistics output once per minute

## Gossip Mode Algorithm

### Neighbor Calculation (neighbours)

Node neighbors are the next `N` nodes in round-robin:
- Node 2 with `neighbours=2` and 8 nodes: neighbors = {3, 4}
- Node 6 with `neighbours=3` and 8 nodes: neighbors = {7, 0, 1} (wrap around)

### Target Selection

At the beginning of each round, a node selects random `M` nodes from its neighbors:
1. RNG seed is calculated as `slot * prime1 + node_index * prime2`
2. This ensures deterministic selection within a round
3. Different nodes select different targets (different seeds)

### Distribution and Forwarding

1. **Data creator** sends data to its targets
2. **Recipient** forwards data to its targets
3. **Tracking**: each node remembers who it already sent data to (slot, source_node) → {sent_to}
4. **Deduplication**: data is not sent repeatedly to the same node

### Propagation Example

```
Node 0 creates data, neighbours=3, targets=2

Step 1: Node 0 → targets {1, 3}
Step 2: Node 1 → targets {2, 4} (doesn't send to 0 - already received)
        Node 3 → targets {4, 5}
Step 3: Node 2 → targets {3, 5} (3 already received)
        Node 4 → targets {5, 6}
        ...
```

Data propagates exponentially until it reaches all nodes.

## Configuration Parameters (config.hpp)

| Parameter | Default Value | Description |
|----------|----------------------|----------|
| kSlotDurationMs | 1000 | Slot duration (ms) |
| kAdditionalGenerators | 0 | Number of additional generators (K) |
| kChunkSize | 1200 | Chunk size (bytes) |
| kDataSize | 1048576 | Data size (1MB) |
| kRecoveryRatio | 3 | Total/data chunks ratio |
| kStatsIntervalMs | 60000 | Statistics interval (ms) |

## Tests

### Erasure Coding Mode Tests
- Slot calculation
- Generator determination
- NetData distribution order
- GF(2^8) operations
- Erasure coding: encoding and decoding
- NetData serialization
- Full integration test

### Gossip Mode Tests
- Round-robin neighbors calculation
- is_neighbour check
- Target selection from neighbors
- Target selection determinism
- Different targets for different nodes
- GossipData serialization
- Data propagation in network
- Duplicate send prevention
- Check that source doesn't receive data back
- Integration test: all nodes receive data

## Dependencies

- C++23 (GCC 11+ / Clang 14+)
- nlohmann/json (fetched via FetchContent)
- Linux (epoll for asynchronous I/O)

## License

MIT
