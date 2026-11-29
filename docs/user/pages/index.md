# usdcc User Guide

usdcc is an editor for [OpenUSD](https://openusd.org) scenes. It opens USD stages, shows
them in 3D viewports, and lets you inspect and change their prims, attributes, layers and
materials.

This guide is being written. These are its pages so far:

| Page | What it covers |
|---|---|
| [Getting started](getting-started.md) | Install usdcc, open a scene, select and move a prim, change a value, save |
| [The interface](interface.md) | What each part of the window is, how panels dock, and what workspaces are |
| [Moving around the viewport](viewport-navigation.md) | Orbit, pan and zoom with a mouse or trackpad, and how to use another application's mouse buttons |
| [Render nodes: usdcc_node](render-nodes.md) | usdcc without a window: rendering and checking stages from the command line, render nodes and a queue server |
| [The relay](relay.md) | Connecting usdcc programs on different networks, and running a relay |
| [Rendering on other machines: how to](render-network-howto.md) | Step-by-step guides: farm rendering, spare machines, a studio queue, working from home |

![The usdcc window with the sample scene open](images/window-overview.png)

## The sample scene

The pages use one small scene, a table with a few things on it:
[table.usda](sample/table.usda). Download it to follow along, or use any USD file of your own.

## Keys on macOS

The guide names keys as Windows and Linux do. On macOS:

| The guide says | On macOS press |
|---|---|
| ++ctrl++ | ++cmd++ |
| ++alt++ | ++option++ |

The menus are in the title bar on Windows and Linux, and in the menu bar at the top of the
screen on macOS. **Edit > Settings** is **usdcc > Settings** on macOS.
