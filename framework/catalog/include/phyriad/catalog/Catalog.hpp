// framework/catalog/include/phyriad/catalog/Catalog.hpp
// catalog pillar — umbrella include.
//
// Pulls in the full public surface: the artifact-kind enum (ArtifactKind), the POD
// primitive types (ToolDescriptor, CapabilityTag/SideEffects, ToolArgs/ToolResult,
// ToolHandle) and the ToolRegistry singleton — the shipped TOOL kind. A consumer that
// wants the whole pillar includes only this header.
#pragma once

#include <phyriad/catalog/ArtifactKind.hpp>
#include <phyriad/catalog/CapabilityTag.hpp>
#include <phyriad/catalog/ToolDescriptor.hpp>
#include <phyriad/catalog/ToolHandle.hpp>
#include <phyriad/catalog/ToolIO.hpp>
#include <phyriad/catalog/ToolRegistry.hpp>

// Made with my soul - Swately <3
