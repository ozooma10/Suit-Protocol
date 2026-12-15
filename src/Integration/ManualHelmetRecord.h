#pragma once

#include "Core/PresentationState.h"
#include "Integration/OSFPersistenceAPI.h"

namespace SuitProtocol::ManualHelmetRecord
{
    inline constexpr auto kType = OSF_PERSISTENCE_FOURCC('M', 'A', 'N', 'U');

    inline bool Write(OSFRecordWriterV1* writer, ManualHelmet helmet)
    {
        return helmet == ManualHelmet::Unset ||
            (writer->OpenRecord(writer, kType, 1) && writer->WriteRecordData(writer, &helmet, sizeof(helmet)));
    }

    inline bool Read(OSFRecordReaderV1* reader, std::uint32_t version, std::uint32_t length, ManualHelmet& helmet)
    {
        if (helmet != ManualHelmet::Unset || version != 1 || length != sizeof(helmet)) return false;
        ManualHelmet value{};
        if (reader->ReadRecordData(reader, &value, sizeof(value)) != sizeof(value) ||
            (value != ManualHelmet::Sealed && value != ManualHelmet::Stowed)) return false;
        helmet = value;
        return true;
    }
}
