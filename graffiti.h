// Signs a player's spray so the server takes it. We have no graffiti items,
// this is only the signature. This file lists what other files may use from
// graffiti.cpp.

#pragma once

namespace Graffiti
{

void Initialize();
bool SignMessage(PlayerDecalDigitalSignature &message);

} // namespace Graffiti