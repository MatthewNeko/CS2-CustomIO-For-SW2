#pragma once

// Minimal enum-only declaration matching s2sdk/common/network_connection.proto so official
// s2sdk headers (<entity2/entitysystem.h>, <engine2/inetworkserverservice.h>) compile without
// protoc or /MT libprotobuf.lib. These headers only reference ENetworkDisconnectionReason in
// unused virtual method signatures.
enum ENetworkDisconnectionReason : int {
    NETWORK_DISCONNECT_INVALID = 0,
};
