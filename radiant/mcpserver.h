#pragma once

class PreferencesPage;

// Constructed/destroyed by the Radiant object (radiant/plugin.cpp), mirroring
// the other built-in subsystems. MCPBridge_Construct registers the
// MCP/enableBridge and MCP/developer preferences and the MCP preferences
// page; the listener itself starts deferred (QTimer) once preferences have
// been loaded, and only when MCP/enableBridge is on.
void MCPBridge_Construct();
void MCPBridge_Destroy();

// Body of the "MCP" preferences page. Defined in mcpserver.cpp next to the
// bridge it configures; registered from MCPBridge_Construct().
void Mcp_constructPreferences( PreferencesPage& page );
