# The protocol server

`thcli serve` lets a client program drive the tool over the Model Context Protocol. The client starts the
server as a child process and talks to it on its standard streams; every form of the command table is a
tool the client may call, and each call runs the line of that form as a child process of the server, the
way it would run typed into a console with `--json`. What the client gets back is the JSON document of the
line.

## Starting it

```powershell
thcli serve <game root> [--read <folder>]... [--max-result <bytes>] [--timeout <seconds>]
thcli serve <game root> --work <folder> [--read <folder>]... [--max-result <bytes>] [--timeout <seconds>]
```

A client program is told the command (the full path of `thcli.exe`) and its arguments, for example
`serve D:\Games\Overlord --work D:\Mods\work`, and starts the server itself. The server reads one JSON-RPC
message a line on stdin and writes one a line on stdout, UTF-8, each line ended by a line feed; a line ends
at its line feed whatever bytes it holds, a carriage return in front of the line feed is dropped, and a byte
order mark in front of the first line is passed by. The log of the tool goes to stderr. When stdin ends the
server finishes the calls it has taken and ends with 0, so a file of requests piped in is answered as a
batch. `thcli help serve` prints the forms. The server opens no socket and starts nothing but its own
executable.

The server is bound to one installation, `<game root>`, a folder that holds `Resources`. The options:

| option | what it does |
|---|---|
| `--work <folder>` | the folder the calls write into and may read from. Without it the forms that write are no tools. It may neither lie in the game root nor hold it; the server refuses to start then. |
| `--read <folder>` | a folder the calls may read files under besides the game root and the work folder, such as the folder of a save slot; once per folder |
| `--max-result <bytes>` | the largest JSON document a call may answer with; 262 144 unless given |
| `--timeout <seconds>` | how long the line of one call may run; 600 unless given |

A wrong call of `serve` itself ends with 2 and its usage on stderr, as any other command; a folder that is not
there, a game root without `Resources`, a work folder that overlaps the game root or a folder whose path holds
`;` ends it with 1. `serve` takes no `--json`: its stdout carries the messages.

## The messages

The server answers `initialize`, `ping`, `tools/list`, `tools/call`, `resources/list`, `resources/read` and
`resources/templates/list`, and takes the notifications `notifications/initialized` and
`notifications/cancelled`; any other notification is passed by.

- `initialize` answers the revision the client asks for when it is `2025-11-25`, `2025-06-18` or `2024-11-05`.
  A client that asks for `2025-03-26` gets `2024-11-05`: that revision obliges a server to take a batch, which
  this one does not, and its clients speak the revision before it too. Any other revision gets `2025-11-25`.
  The revision `2026-07-28` is not spoken yet: it has no `initialize`, and its `server/discover` is answered
  -32600 at once, on which a client that speaks both falls back to `initialize`. The capabilities name `tools`
  and `resources` (no subscription, no list that changes); `serverInfo` is the name `towerheart` and the
  version of the tool; `instructions` say once the rules the tools share: how a path and a file with a chunk
  are written, a number, the game root and the cache given as true, the result; and where the guide is.
- `ping` answers an empty result, also before `initialize`.
- `tools/list` answers every tool in one page, in the order of the help.
- `tools/call` runs one tool; see below.
- `resources/list`, `resources/read` and `resources/templates/list` serve the guide; see "The guide as
  resources" below.

An id comes back as it was sent, a number as that number. An id that JSON does not spell, which the reader of
the tool would take (`+5`, `05`, `.5`, a string with a control character in it), is refused (-32600, the id
null) rather than written back. The errors of the protocol:

| code | when |
|---|---|
| -32700 | a line that is no JSON, or not UTF-8, a byte order mark past the first line, a `\u` half of a pair alone or `\u` without four hexadecimal digits; the id is null |
| -32600 | an array (a batch is not taken: one message a line), an object that is no request (no `jsonrpc` `"2.0"`, no method, an id JSON does not spell), or a request other than `initialize` and `ping` before `initialize` |
| -32601 | a method the server does not know (`resources/subscribe` too) |
| -32602 | a tool the server does not have, a call without the name of a tool or with arguments that are no object, a cursor in `tools/list` or `resources/list`, `resources/read` without a uri |
| -32002 | `resources/read` of a uri the server has no page of; the uri is in `data` |
| -32603 | anything thrown while the server answered a message or ran a call; the next line is read |

Everything else the server has to say about a call is the result of that call (below), which a client reads
and mends its call from. A character past the basic plane may come as UTF-8 or as a pair of `\u` halves.

## The tools and their inputs

Every form of every command but those of `help` and of `serve` is a tool: 38 without `--work`, 62 with it.
The name of a tool is the id of its form with every character other than a letter, a digit, `_` and `-`
turned into `_`: `lab.set.walk` is `lab_set_walk`, `texture.add` is `texture_add`. The description of a tool
is the description of its form, the groups of options of which exactly one is given, and whether it writes; a
tool that only reads says so in its annotations. The list is 55 984 bytes with a work folder, 26 590 without.

The input of a tool is an object with a property for each argument and each option of its form, named the
same way (`pack|file.8ld` is `pack_file_8ld`, `key A` is `key_A`, `--picture-size` is `picture-size`); no
other property is taken. `texture_add` has an argument and an option both called `chunk`: the argument is
`chunk`, the option `chunk_option`. The required ones are those the form requires, and an argument that names
what the form writes: a tool leaves no path written to a default (`out` of `extract_one`). By the kind of the
value:

| kind | property |
|---|---|
| flag | a boolean; true gives the option, false leaves it out. A flag the form needs has to be true. |
| number | an integer, or a string the command line reads as a number (`"0x10"`, `"-1"`) |
| choice | a string, one of the values the schema lists; the command line reads it, case aside |
| text | a string, as given, an empty one too, also of several lines |
| file, file-or-root | a path read (below); its description says "Path read" |
| file-chunk | `<file>\|<chunk>`: the file a path read, the chunk behind the first bar as given; the record of `lab tree`, `lab hex`, `lab set`, `lab copy`, `lab remove`, the keys of `lab diff` and `lab find`, `texture --from`, `material --texture` (which takes a chunk alone too) |
| out-file, out-folder | a path written (below); its description says "Path written" |
| a repeatable option | an array of its values, one at least |

The installation is no input. An argument that is the game root, and an option of that kind a form needs
(`map.csv --root`, `mod --game`), are given by the server. An option of that kind a form may be given (`--root`
of `map`, `cutscene`, `model`, `effect`, `action`, `layout`) is a boolean: true gives the game root of the
server. A `--cache` option is a boolean too: true gives the folder `cache` below the work folder, and it is
refused without one. A file-or-root left out is the game root. `--json` is always given and is no property.
Two options of one group, or none of them, are refused by the command line itself, as typed.

The line is made by the rules of the command line: a value goes behind its option as `--name=value`, so a
value that starts with dashes stays a value, and a value of several lines is taken there too; a repeatable
option is given once for each item; a flag that is false is left out; when an argument starts with a dash the
arguments follow `--`. A line longer than a command line holds (32 766 characters with the path of the tool)
is refused as `arguments` before anything starts: a long value goes through a file instead (`--value-file` of
`lab set`, `@<file>` in a line of `--set`, `--source-file` of `script set`).

## Paths

A value of a path kind, and the file of a file-chunk, is one of:

- `game:<path>`: below the game root;
- `work:<path>`: below the work folder;
- a relative path: below the game root when it is read, below the work folder when it is written;
- an absolute path.

A path read has to lie under the game root, the work folder or a folder of `--read`; a path written under
the work folder; case aside. The path is first held to the folders by its spelling alone, made absolute and
normal, against each folder as it was given and as it resolved: a path of another machine or another drive
is refused before the disk or the network is asked. Then its links and junctions are followed as far as it
exists and it is held again. Refused before any line runs, with the kind `path`: a path outside the folders,
`..` that climbs out of them, a path relative to a drive or to the root of one (`C:file`, `\file`), the
device namespace (`\\.\`, `\\?\`), a device name in any part of the path (`NUL`, `con.txt`, `COM1`, `LPT9`),
a stream (`file.txt:name`), a wildcard, an empty path, `work:` without a work folder.

## The folders hold where a file is opened

Behind the checks of the server the tool itself holds to the folders. A run of `thcli` is fenced by two
variables of the environment: `TH_READ_FOLDERS`, the folders it may read files under, separated by `;`, and
`TH_WRITE_FOLDER`, the one folder it may write files and make folders under (it may read there too; with only
the first set, the run writes nothing). Every place that opens a file to read, maps a pack, opens a video or
lists the folders of an installation refuses one outside the folders to read, and every place that writes a
file or makes a folder refuses one outside the folder to write, with links followed and case aside, as the
server holds a path; the run fails with 1, and where it opened a file it names the variable (an installation
outside is no installation to it). The server tells the line of every call
its folders this way (the game root, the work folder and the folders of `--read` to read, the work folder to
write) and starts it in the work folder, else in the game root, which it may not write. So a value no kind
names as a path, a picture or a text named by `@<file>` in a line of `--set` for one, is held as well. A
typed line may set the two variables too:

```powershell
$env:TH_READ_FOLDERS = "D:\Games\Overlord;D:\Mods"
$env:TH_WRITE_FOLDER = "D:\Mods\work"
thcli lab tree D:\Games\Overlord "D:\Mods\work\copy.prp|[FIRE_BEETLE]MAT\0" --json
```

The index of the templates that `map`, `lab` and an export of a map keep between runs lies in the temporary
folder of the user when a run is not fenced. A fenced run keeps it in `cache\th_cli` (an export
`cache\th_export`) below its folder to write, and one with no folder to write builds it afresh every run (a
cold pass of every pack, some seconds), so a server without `--work` writes nothing anywhere. What the tool
reads of its own beside its executable is no file of a call. The guard of the command line that never writes
into the game stays behind all this.

## The result and the kinds of error

The result of `tools/call` is one text block: the JSON document of the line as it printed it (its line ends a
line feed alone), and `isError` true when the line did not end with 0. That document is what `thcli ... --json`
prints, also its error document: `usage`, `failed` or `internal`; a file refused by the fence of the line is
`failed`, with the variable named.

What the server itself refuses or finds about a call is a result of the same shape, `{"error": {"kind",
"message"}}`, with `isError` true; the message says what to mend:

| kind | when |
|---|---|
| `arguments` | a property the tool does not have, a required one missing, a value of the wrong type, a number that is none, a flag the form needs given false, an empty array, an optional argument left out in front of one given, a NUL character, a line longer than a command line |
| `path` | a path refused (above), a cache without a work folder |
| `too-large` | the document of the line is longer than `--max-result`; what the line wrote is written |
| `timed-out` | the line ran past `--timeout` and was ended; a file it was writing may be cut short |
| `child` | the line could not be started, or it ended without one JSON document on stdout (a crash): the message gives its exit code and the end of its stderr |

## The guide as resources

The pages of the guide (`thcli guide` lists them) are baked into the tool, and the server offers each as a
resource: no file is read for it, and the folders of the server play no part.

- `resources/list` answers every page in one page, no cursor: `uri` `towerheart://guide/<id>`, `name` the id,
  `title` the first heading of the page, `description` the first sentence under it, `mimeType`
  `text/markdown`, `size` its bytes. A client of `2024-11-05` gets no `title` and no `size`, which that
  revision does not have.
- `resources/read` with that uri answers one text item: the uri, `text/markdown` and the page as it is
  written. A uri the server has no page of is -32002 `Resource not found`.
- `resources/templates/list` answers an empty list: every page has a uri of its own.

A client that takes no resources reads the same pages through the tools `guide` (the list), `guide_page`
(a page by its id) and `guide_search` (the lines that hold a text, each with its page, heading and line).

## The limits

- One call runs at a time, in the order the calls came; the others wait. `ping`, `tools/list` and a
  cancellation are answered while a call runs. `notifications/cancelled` for the call that runs ends its
  line, for one that waits takes it out; neither gets a reply.
- The document of a call is at most `--max-result` bytes, which only the one who starts the server sets. Most
  lines print a few kilobytes; `map` of the Tower prints 532 787 bytes without one flag and more than a
  megabyte with `--entities`. A client can ask for a narrower line (a filter such as `--kind` and `--search`,
  fewer flags, a form that writes into the work folder instead, `map.csv`), or ask the owner for a server
  started with a larger limit.
- A line runs at most `--timeout` seconds. A line that runs as a child ends with the server: it never outlives
  it, and it never holds the streams of the server; what it prints reaches the client only as the result of
  its call.

## What it does not do

- It offers tools and the pages of the guide as resources, nothing else: no prompts, no structured content
  beside the text, no progress notifications, no subscription to a resource, no list of tools or resources
  that changes while it runs.
- It speaks on its standard streams only: no network transport.
- It runs nothing but the lines of its own executable, and no line inside the server itself.
- It speaks no revision without `initialize` (`2026-07-28`) and takes no batch.
