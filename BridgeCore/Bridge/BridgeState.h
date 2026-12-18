#pragma once

namespace Bridge {

enum class BridgeState {
    Idle,
    DStarLinking,
    DStarLinked,
    YsfLinking,
    YsfLinked,
    M17Linking,
    EchoLinkLinking,
    AllStarLinking,
    DmrLinking,
    BridgeActive, // every enabled link is up, ready to relay
    TxFromDStar,  // relaying a transmission that originated on the D-Star side
    TxFromYsf,    // relaying a transmission that originated on the YSF side
    TxFromM17,    // relaying a transmission that originated on the M17 side
    TxFromEchoLink,
    TxFromAllStar,
    TxFromDmr,
    Error,
};

} // namespace Bridge
