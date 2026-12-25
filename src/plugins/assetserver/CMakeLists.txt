# The usdcc:// protocol of remote assets: a library on a usdcc asset server
# (docs/in-progress/ASSET_SERVER.md, src/usdcc_assetserver).
usdcc_add_asset_protocol(usdccAssetServerProtocol
    ID org.usdcc.assetserver
    NAME "Asset Server"
    VERSION 1.0.0
    DESCRIPTION "Loads USD assets from the libraries of a usdcc asset server through usdcc:// paths, with named servers and environments."
    RESOLVER UsdccAssetServerResolver
    SCHEMES usdcc
    SOURCES src/assetserver_protocol.cpp
    OUTPUT_DIR "${CMAKE_BINARY_DIR}/plugins/assetserver")
