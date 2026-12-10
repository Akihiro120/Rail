#pragma once

// single include for the whole Rail library
#include "Rail/Logging.h" // IWYU pragma: export

#include "Rail/Event/Event.h"      // IWYU pragma: export
#include "Rail/Event/EventBatch.h" // IWYU pragma: export
#include "Rail/Event/EventRef.h"   // IWYU pragma: export
#include "Rail/Event/EventStore.h" // IWYU pragma: export
#include "Rail/Event/Ticket.h"     // IWYU pragma: export

#include "Rail/Station/Station.h"          // IWYU pragma: export
#include "Rail/Station/TypeList.h"         // IWYU pragma: export
#include "Rail/Station/TypePool.h"         // IWYU pragma: export
#include "Rail/Station/TypePools/InOut.h"  // IWYU pragma: export
#include "Rail/Station/TypePools/Input.h"  // IWYU pragma: export
#include "Rail/Station/TypePools/Output.h" // IWYU pragma: export

#include "Rail/Network/Network.h"        // IWYU pragma: export
#include "Rail/Network/NetworkEvents.h"  // IWYU pragma: export
#include "Rail/Network/NetworkRailing.h" // IWYU pragma: export
