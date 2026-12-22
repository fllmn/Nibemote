# Nibemote

Vocabulary for the Nibe internal bus as this project works with it: a device that observes
bus traffic independently and can optionally impersonate one selected node profile.

## Language

**Master**:
The control unit that owns the bus and drives every exchange by polling nodes.
_Avoid_: host, controller, server

**Panel**:
The display unit on address 0x00F9 running the panel firmware. It shares its display hardware
with the room unit.
_Avoid_: display card, HMI, handset

**Room unit**:
The Nibe RE 10 on address 0x00FA: the same display hardware as the panel, but different firmware,
a wired temperature sensor and a reduced function set.
_Avoid_: second display, remote panel, extra panel

**F20xx**:
The Nibe heat-pump unit family the VVM300 supports (F2025, F2030, F2040, …) — "the heat pump" on
the bus, address 0x41C9. This repo's wire evidence (the address, the cmd 0x65 word layout, the
cmd 0x71 status block) comes from one F2025; other family units are unverified (docs/hypotheses.md).
_Avoid_: assuming one unit's address or layout covers the whole family

**Node profile**:
The identity and firmware behavior associated with one kind of emulated node: the panel or the
room unit. It does not select different display hardware or define which other nodes the sniffer
can observe.
_Avoid_: node type, device mode, hardware variant

**Key controls**:
The explicitly enabled cmd-0x40 key and knob input path for the selected node. It is separate
from raw-frame experiments, register probes, menu-state queries and menu replies.
_Avoid_: panel controls, raw controls, experiment mode

**Emulator**:
The mode in which this project answers polls and transmits as the selected node profile.
_Avoid_: active mode, master mode

**Sniffer**:
The always-on, profile-independent observation of bus traffic. It records bytes and decodes
frames from other nodes, including the master, heat pump, relay board, accessory, and physical
display nodes. It runs whether or not the emulator is on; it is not an unactivated emulator.
_Avoid_: passive mode, capture mode, tap, monitor

**Exchange**:
One poll and everything the bus does in response, until the bus falls silent again.
_Avoid_: transaction, conversation, session (a menu session is a different thing)

**Poll**:
The master's invitation to one node to speak.
_Avoid_: invitation, prompt

**Grant**:
The master's acknowledgement that a node may send the frame it announced.
_Avoid_: permission, turn

**Frame**:
The addressed, length-tagged, checksummed unit of data a node sends inside an exchange.
_Avoid_: packet, message

**Query**:
A command the emulated node sends to the master, with the payload it carries and the rule for
sending it again.
_Avoid_: probe, request (the content request is one query among others), command
(the command byte is part of a query)

**Answer**:
The frame a query is met with, when it is met with one. Not every query is answered.
_Avoid_: reply (the node's reply to a poll is a different thing), response

**Outcome**:
How a query ends: an answer, a NAK, a refusal, or silence.
_Avoid_: result, status

**NAK**:
The control byte a receiver sends when it made out a frame but its checksum was wrong.
_Avoid_: error, negative acknowledgement

**Refusal**:
An ETX from the master in place of an answer: the frame was valid, the command was not
understood.
_Avoid_: error, rejection

**Our slot**:
The exchanges in which the master polls the selected node's address.
_Avoid_: display slot, our turn

**Screen state**:
What the selected node is showing: the three text rows, the row-1 symbol strip, and the knob's
placement.
_Avoid_: display state, UI state, snapshot
