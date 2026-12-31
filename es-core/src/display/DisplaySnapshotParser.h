//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplaySnapshotParser.h
//
//  Parses the display-status JSON document of the display snapshot stream.
//

#ifndef ES_CORE_DISPLAY_SNAPSHOT_PARSER_H
#define ES_CORE_DISPLAY_SNAPSHOT_PARSER_H

#include "display/DisplayManager.h"
#include "rapidjson/document.h"

#include <string>

namespace DisplaySnapshotParser
{
    bool parse(const rapidjson::Value& value, DisplaySnapshot& snapshot, std::string& error);
} // namespace DisplaySnapshotParser

#endif // ES_CORE_DISPLAY_SNAPSHOT_PARSER_H
