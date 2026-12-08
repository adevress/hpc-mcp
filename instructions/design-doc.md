
# First draft

This is the intended design document for mcp-hpc

mcp-hpc is an attended twin process system to allow safe and efficient HPC cluster control.

HPC clusters are traditionnally managed by slurm. Interaction with the HPC resources (nodes, GPU, filesystem) is done through the login node (frontend) using slurm commands.
The nodes of the HPC clusters are accessible through allocations and through the slurm CLI tools.

In the age of A.I agentic coding, there is several problem with this model:
- The agent access the cluster using SSH keys or/and SSH agents, which has pretty unfortunate consequences for security because the agent can impersonnate you anywhere where the key is used.
- The agent has a full access to the distributed filesystem of the cluster under the user rights. That allow the agent to potentially alter, delete or fake other results or input dataset.
- The agent has a full access to the slurm scheduler and can launch any number of job without control, or worst.. cancel some other.
- The agent tend to use more tokens that it need to do, mainly because he need to discover and understand the cluster structure.
- The agent tend to execute excessively on the frontend node, which can slow down the system and damage the usability for other users.
- The agent can suffer of environment contamination (modules, bashrc, etc) due to the lack of sandboxing


# Proposed solution

We want in this work to tackle these problems by creating a system able to efficiently control an HPC cluster through the MCP protocol. 

There is several good technical reasons to that:

- The MCP protocol became in 2026 the de-factor standard for agents to access and control resources
- MCP can allow a much more fine grain and efficient control of the cluster than 'naive' discovery through SSH
- The system can include a sandboxing mechanism to minimzer potential damages caused by an agent out of track
- It to integrate with debug partition and avoid excessive frontend usage.
- Data transfer and Software deployment could be integrated properly without requiring manual copy by the agent.


# Proposed architecture

- One binary, two components:
 - The mcp-hc server: Local program exposing the MCP server to the agent on the user workstation
 - The mcp-hpc executor: Remote program on the cluster, providing access to slurm and cnnected to the controller
 - Each component is a subcommand of the main binary
 - The server and the executor communicate together through a tailpeer tunnel. The token of connection is provided by the server


# The server
- The server will expose an HTTP port. This port will expose both the MCP for the server and a Web Gui

## WebGUI

- The webgui will need a specific token to connect that will be printed on stdout when the server start
- The webgui will allow to:
 - List the connected executors
 - *per executor*, list the connected resources (slurm nodes, partitions),  capability (queues) and hardware property (doc)
 - *per executor*, Allow remote file access and file transfer. The GUI will allow to browser file interactively 
 - Define sandbox that will be translated to bubulle wrap jail on the executor and do:
   - allow to select path that are readable or not
   - allow to select a working directory
   - Allow to allow or disallow network
   - unshare some specific namespace

## MCP

- The MCP server will be accessible through a token generated and visible on the webgui
- The MCP API will allow to discover the details of the queues / partitions / occupancy of slurm
- The MCP API will allow to submit job (with a selected size : -n , -N, --exclusive, -p, -q, -A )
- The MCP API will allow to fetch and visualize logs and status of jobs
- The MCP API will allow to do file operations *in* in the sandbox that was defined before
- The MCP API will allow to get the details of the hardware of a node ( cpu, cores, memory, NIC, GPUS).

# The executor

- The executor will be able to detect that it is a slurm cluster and call / parse


# details

Subcomands are `mhpc executor` and `mhpc serve`


# Implementation
- Use [Dojio](https://github.com/radiostreams/dojio) and [Kiwaii](https://github.com/adevress/kiwaii) for the HTTP and async I/O support 
- Fetch the coding guidelines, AGENTS.md, packaging guidelines from Dojio.
- Use libfmt, doctest, cmake and nanobench
- Use HTMX for the WebGUI. Minimize JS usage.
- Use [tailpeer](https://github.com/adevress/tailpeer) for the tunnel between server and executor
- Use cxx opts for options
- Use Nix for packaging
