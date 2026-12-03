#!/bin/bash
# Build and run the synchronized receiver
# Compatible with Unix-like systems (Linux, macOS, WSL, MinGW)

set -e

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$PROJECT_DIR"

echo "=== Building Receiver (Frozen Protocol) ==="
mkdir -p build
cd build

cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . --config Release

cd ..

echo ""
echo "=== Build Complete ==="
echo ""
echo "To run the receiver on 127.0.0.1:50000 for 60 seconds:"
echo ""
echo "  ./build/receiver 127.0.0.1 50000 - 60"
echo ""
echo "Expected output:"
echo ""
echo "  listening on 127.0.0.1:50000"
echo "  received=120 accepted=120 lost=0 duplicate=0 out_of_order=0..."
echo ""
