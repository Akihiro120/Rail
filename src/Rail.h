#pragma once

// single include for the whole Rail library
#include "Rail/Logging.h" // IWYU pragma: export

#include "Rail/Event/Event.h"         // IWYU pragma: export
#include "Rail/Event/EventBatch.h"    // IWYU pragma: export
#include "Rail/Event/EventIterator.h" // IWYU pragma: export
#include "Rail/Event/EventRef.h"      // IWYU pragma: export
#include "Rail/Event/EventStore.h"    // IWYU pragma: export

#include "Rail/Station/Ports.h"               // IWYU pragma: export
#include "Rail/Station/Ports/Data.h"          // IWYU pragma: export
#include "Rail/Station/Ports/Modify.h"        // IWYU pragma: export
#include "Rail/Station/Ports/Read.h"          // IWYU pragma: export
#include "Rail/Station/Ports/Resources.h"     // IWYU pragma: export
#include "Rail/Station/Ports/Write.h"         // IWYU pragma: export
#include "Rail/Station/Ports/WriteDeferred.h" // IWYU pragma: export
#include "Rail/Station/Ports/WriteShared.h"   // IWYU pragma: export
#include "Rail/Station/Station.h"             // IWYU pragma: export

#include "Rail/Network/Network.h"       // IWYU pragma: export
#include "Rail/Network/NetworkEvents.h" // IWYU pragma: export

#include "Rail/Resource/Id.h"              // IWYU pragma: export
#include "Rail/Resource/ResourceStation.h" // IWYU pragma: export
