#!/bin/bash

# Universal Shadow configuration generation script
# Usage:
#   ./generate_shadow_config.sh [OPTIONS]
#
# Options:
#   --nodes N              Number of nodes (default: 100)
#   --time TIME            Simulation time (default: 110s)
#   --mode MODE            Mode: ec or gossip (default: ec)
#   --neighbours N         Number of neighbors for gossip (default: 10)
#   --targets N            Number of targets for gossip (default: 5)
#   --topology TYPE        Topology: switch or atlas (default: switch)
#   --atlas-path PATH      Path to Atlas GML file (for --topology atlas)
#   --bitfields            Enable bitfield mode (for EC mode only)
#   --additional-generators K  Number of additional data generators (K, default: 0)
#   --data-size SIZE       Data size in bytes (default: 262144 = 256 KB)
#
# Examples:
#   ./generate_shadow_config.sh --nodes 1000 --time 200s --mode ec
#   ./generate_shadow_config.sh --nodes 200 --mode gossip --neighbours 50 --targets 8
#   ./generate_shadow_config.sh --nodes 200 --topology atlas --atlas-path ./atlas.gml

# Determine script directory (absolute path)
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Default parameters
NODE_COUNT=100
STOP_TIME="110s"
MODE="ec"
NEIGHBOURS=10
TARGETS=5
TOPOLOGY="switch"
ATLAS_PATH=""
BASE_PORT=8080
USE_BITFIELDS=false
ADDITIONAL_GENERATORS=""
DATA_SIZE=""

# Parse arguments
while [[ $# -gt 0 ]]; do
  case $1 in
    --nodes)
      NODE_COUNT="$2"
      shift 2
      ;;
    --time)
      STOP_TIME="$2"
      shift 2
      ;;
    --mode)
      MODE="$2"
      shift 2
      ;;
    --neighbours)
      NEIGHBOURS="$2"
      shift 2
      ;;
    --targets)
      TARGETS="$2"
      shift 2
      ;;
    --topology)
      TOPOLOGY="$2"
      shift 2
      ;;
    --atlas-path)
      ATLAS_PATH="$2"
      shift 2
      ;;
    --bitfields)
      USE_BITFIELDS=true
      shift
      ;;
    --additional-generators)
      ADDITIONAL_GENERATORS="$2"
      shift 2
      ;;
    --data-size)
      DATA_SIZE="$2"
      shift 2
      ;;
    --help|-h)
      head -20 "$0" | tail -19
      exit 0
      ;;
    *)
      echo "Unknown option: $1"
      echo "Use --help for help"
      exit 1
      ;;
  esac
done

# Check mode
if [[ "$MODE" != "ec" && "$MODE" != "gossip" ]]; then
  echo "Error: MODE must be 'ec' or 'gossip'"
  exit 1
fi

# Check topology
if [[ "$TOPOLOGY" != "switch" && "$TOPOLOGY" != "atlas" ]]; then
  echo "Error: TOPOLOGY must be 'switch' or 'atlas'"
  exit 1
fi

# Check Atlas path
if [[ "$TOPOLOGY" == "atlas" && -z "$ATLAS_PATH" ]]; then
  echo "Error: For --topology atlas you need to specify --atlas-path"
  exit 1
fi

if [[ "$TOPOLOGY" == "atlas" && ! -f "$ATLAS_PATH" ]]; then
  echo "Error: File $ATLAS_PATH not found"
  exit 1
fi

# Absolute path to Atlas file
if [[ "$TOPOLOGY" == "atlas" ]]; then
  ATLAS_PATH=$(realpath "$ATLAS_PATH")
fi

echo "======================================================"
echo "  Shadow Configuration Generation"
echo "======================================================"
echo "Parameters:"
echo "  Number of nodes: $NODE_COUNT"
echo "  Simulation time:  $STOP_TIME"
echo "  Mode:            $MODE"
if [[ "$MODE" == "gossip" ]]; then
  echo "  Neighbors (gossip):  $NEIGHBOURS"
  echo "  Targets (gossip): $TARGETS"
fi
echo "  Topology:        $TOPOLOGY"
if [[ "$TOPOLOGY" == "atlas" ]]; then
  echo "  Atlas GML:        $ATLAS_PATH"
fi
if [[ -n "$ADDITIONAL_GENERATORS" ]]; then
  echo "  Additional generators: $ADDITIONAL_GENERATORS"
fi
if [[ -n "$DATA_SIZE" ]]; then
  echo "  Data size: $DATA_SIZE bytes ($((DATA_SIZE / 1024)) KB)"
fi
echo "======================================================"

# Generate file names
JSON_FILE="shadow_nodes_${NODE_COUNT}.json"
YAML_FILE="shadow_${NODE_COUNT}_${MODE}"
if [[ "$TOPOLOGY" == "atlas" ]]; then
  YAML_FILE="${YAML_FILE}_atlas"
fi
YAML_FILE="${YAML_FILE}.yaml"

# Generate JSON file with nodes
echo "Generating $JSON_FILE..."
echo "[" > "$JSON_FILE"

for i in $(seq 0 $((NODE_COUNT-1))); do
  node_id=$((i + 1))
  third_octet=$(( (node_id - 1) / 255 ))
  fourth_octet=$(( ((node_id - 1) % 255) + 1 ))
  ip_addr="10.0.$third_octet.$fourth_octet"
  
  if [ $i -eq $((NODE_COUNT-1)) ]; then
    echo "    {\"ip\": \"$ip_addr\", \"port\": $BASE_PORT}" >> "$JSON_FILE"
  else
    echo "    {\"ip\": \"$ip_addr\", \"port\": $BASE_PORT}," >> "$JSON_FILE"
  fi
done

echo "]" >> "$JSON_FILE"
echo "✅ Generated $JSON_FILE"

# Generate YAML file
echo "Generating $YAML_FILE..."

cat > "$YAML_FILE" << EOF
general:
  stop_time: $STOP_TIME
  log_level: info
  parallelism: 0
  
network:
EOF

# Add network configuration
if [[ "$TOPOLOGY" == "switch" ]]; then
  cat >> "$YAML_FILE" << EOF
  graph:
    type: 1_gbit_switch

EOF
else
  cat >> "$YAML_FILE" << EOF
  graph:
    type: gml
    file:
      path: "$ATLAS_PATH"
  use_shortest_path: true

EOF
fi

# Add nodes
echo "hosts:" >> "$YAML_FILE"

for i in $(seq 0 $((NODE_COUNT-1))); do
  node_id=$((i + 1))
  third_octet=$(( (node_id - 1) / 255 ))
  fourth_octet=$(( ((node_id - 1) % 255) + 1 ))
  ip_addr="10.0.$third_octet.$fourth_octet"
  
  # Determine launch arguments
  if [[ "$MODE" == "ec" ]]; then
    if [[ "$USE_BITFIELDS" == "true" ]]; then
      ARGS="$SCRIPT_DIR/$JSON_FILE $i --bitfields"
    else
      ARGS="$SCRIPT_DIR/$JSON_FILE $i"
    fi
    # Add additional-generators if specified
    if [[ -n "$ADDITIONAL_GENERATORS" ]]; then
      ARGS="$ARGS --additional-generators $ADDITIONAL_GENERATORS"
    fi
  else
    ARGS="$SCRIPT_DIR/$JSON_FILE $i --neighbours $NEIGHBOURS --targets $TARGETS"
    # Add additional-generators if specified (for gossip mode too)
    if [[ -n "$ADDITIONAL_GENERATORS" ]]; then
      ARGS="$ARGS --additional-generators $ADDITIONAL_GENERATORS"
    fi
  fi
  # Add data-size if specified
  if [[ -n "$DATA_SIZE" ]]; then
    ARGS="$ARGS --data-size $DATA_SIZE"
  fi
  
  cat >> "$YAML_FILE" << YAML_EOF
  node$i:
    network_node_id: 0
    processes:
    - path: $SCRIPT_DIR/build/ec_udp_prototype
      args: $ARGS
      start_time: 1s
      expected_final_state: running
    ip_addr: $ip_addr
    bandwidth_down: 1 Gbit
    bandwidth_up: 1 Gbit

YAML_EOF
done

echo "✅ Generated $YAML_FILE"
echo "======================================================"
echo "  Generation complete!"
echo "======================================================"
echo ""
echo "To run:"
echo "  shadow $YAML_FILE"
