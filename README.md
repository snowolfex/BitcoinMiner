# Bitcoin Miner (Native Windows / C++ Win32)

A native Windows app with two clearly separate activities:

- **Start Demo** searches practice block headers offline. Demo hashes earn nothing.
- **Start Solo (real)** connects to CKPool's solo service using Stratum V1,
  builds real coinbase/merkle-root/header work, hashes it on selected CPU workers
  and/or a DirectCompute-capable graphics card,
  and submits matching shares and network-target candidates. CKPool handles
  full-block construction and broadcast.

**A normal CPU should be expected to earn nothing.** Solo mining is not a
steady-payment pool: accepted shares do not earn money. Only finding a whole
Bitcoin block that the network accepts can result in a reward. Electricity
and heat still cost money. This is educational software, not a production or
profitability guarantee.

## Step-by-step: real solo mining

1. Open your Bitcoin mainnet wallet. Back up recovery words privately offline.
   Never enter recovery words, private keys, or a wallet password in this miner.
2. Copy an on-chain Bitcoin receiving address or `bitcoin:` payment request
   from your wallet, never recovery words. Mainnet addresses usually start
   `bc1`, `1`, or `3`.
3. Open `BitcoinMiner.exe`. Click **Paste** under **Receiving address**. Surrounding
   whitespace is removed and a `bitcoin:` request is reduced to its address.
   Expired requests are rejected; request amounts, labels and other options do
   not configure mining or payments.
   The clipboard indicator shows the complete detected address and whether it
   matches the address in the receiving-address field. Click the indicator or
   **Paste** to use the current clipboard address. Compare the entire address
   with your wallet. **Copy address** checksum-checks and copies it;
   checksum validity does not prove that the address belongs to you.
4. Choose **CPU threads** (0 through your logical processor count). Optionally
   check **Use GPU** and select your graphics card. Zero CPU threads means
   GPU-only mining and requires Use GPU. Click **Start Solo (real)**.
   Check the displayed destination address, selected hardware and
   warnings, then choose **Yes**. No deposit, activation payment, pool account,
   wallet password, or full Bitcoin node is required for this service.
5. Wait for **SOLO: hashing real work (no payout yet)**. The log separately
   reports subscription, address authorization, incoming jobs, submissions,
   accepted/rejected shares, and errors. Authorization is not a payout.
   After authorization the app requests share difficulty 1; the service
   chooses the actual difficulty and applies changes to subsequent jobs.
   Pool statistics can take a long time to appear at CPU speeds.
6. Click **Stop mining** (or press **Escape**) to disconnect and end hashing.
   Closing an active window asks before stopping.
   Errors/disconnects stop mining; there is no automatic reconnect or startup
   mining. Press **Start Solo (real)** again to retry.
7. Keep your wallet and backup safe. The wallet need not stay open while
   mining. If a valid block ever earns a reward, your wallet can discover the payment
   to your receiving address when synchronized. Newly mined coins have a
   100-block maturity requirement before spending. There is no block/hash to
   import into your wallet and no "claim reward" button.

The address is kept only for the current app session. The miner does not open,
inspect, control or automatically import addresses from any wallet. Paste your
address manually; the clipboard alone cannot verify which wallet request is
currently selected.
**CKPool stats** opens the graphical stats site linked from CKPool's solo
homepage. With a valid receiving address entered, it checks that address's
graphical page first and opens CKPool's raw stats instead if the page is missing
or cannot be checked. The current official raw endpoint is
`https://raw.stats.ckpool.org/users/<address>`, not the retired
`https://solo.ckpool.org/users/<address>` path. If raw stats are unavailable too, it reports the error
instead of opening a 404 page. Neither missing stats nor a check failure proves
whether the miner connected or a submission was accepted; check the activity log.
The address is sent to CKPool's stats services when you click the button.
Raw fallback responses must contain actual user-statistics JSON, not just HTTP
200. CKstats has its own website database; its address search can create a
public website entry. The miner does not create that entry or change its
privacy setting automatically. A website 404 is not a rejected mining share.
The app never reads your wallet file or signs/spends Bitcoin.

## Address entry and window controls

- **Check address** gives inline feedback without connecting. It supports
  mainnet legacy (`1...`), script (`3...`), SegWit (`bc1q...`) and Taproot
  (`bc1p...`) addresses. All-uppercase valid Bech32 addresses are normalized;
  mixed-case or bad checksums remain rejected. Nothing is "fixed" by guessing
  or changing a checksum.
- **Paste**, **Ctrl+V**, and the field's context-menu Paste all handle raw
  addresses or `bitcoin:` requests identically. Invalid, oversized, Lightning,
  testnet, private-key or seed-like input gets specific feedback, not a generic
  rejection. An invalid clipboard paste leaves your existing address untouched.
  Expired or malformed request expiry information is rejected; the current
  address is left unchanged.
- A clipboard monitor watches for newly copied valid Bitcoin receiving
  addresses, shows a compact clipboard-vs-mining
  address indicator, and marks **MATCH** or **MISMATCH** clearly. When not
  mining, click that indicator to apply the detected clipboard address.
  The monitor listens for clipboard events and also re-checks once per second.
  It clears the detected address when the clipboard no longer contains a valid
  address or Bitcoin request; Lightning invoices are not treated as addresses.
- **Clear address** empties the field without closing the app. During solo
  mining it becomes **Stop & clear**, which asks before stopping and clearing.
  The address remains selectable/copyable while mining, but cannot be edited
  until the session stops. Error/disconnect recovery unlocks it automatically.
- **Ctrl+A**, **Ctrl+C**, **Ctrl+V**, **Ctrl+Z**, Delete, the context menu and
  Tab/Shift+Tab work in edit fields. Clear/paste address changes support Undo.
  Enter in the address field validates it; it does not start mining.
- The dark hardware-workbench dashboard uses lavender/mint accents, rounded
  cards, flat rounded buttons, CPU presets, generic chip/card drawings,
  and circular utilization meters. Device names are detected; pictures are
  illustrations, not photos of your particular hardware. Unverified memory,
  temperature and power specifications are not displayed.
  It retains native keyboard-accessible buttons and edit fields,
  DPI-aware sizing, resizing/maximizing and vertical scrolling. Keyboard focus
  automatically scrolls controls into view. Resize/move dismisses tour overlays;
  F1 starts the tour on demand, never automatically over your work.
  At the default 1120 x 800 logical-pixel size (subject to screen size), CPU/GPU cards sit side by side
  below the full-width receiving address, with summary, sparkline, activity log
  and findings below. The findings and log have separate scrollable panels.
  Narrower or shorter windows may require page scrolling; CPU/GPU cards stack
  vertically at narrow widths, and expanded technical/offline sections also
  retain scrolling.
- The **Demo difficulty** slider is always on the dashboard. It changes
  only the practice puzzle, not Bitcoin network or pool share difficulty.
  Expand **Show offline demo / advanced fields** to start a demo or choose the
  nBits target instead (which disables the slider). The advanced fields have
  strict numeric validation and **Reset demo fields** (which does not erase
  the receiving address).
  Demo completion is shown inline/in the log, not a blocking popup.
- **Technical details** reveals nonce, best hash and target without
  cluttering the normal dashboard. Results and targets are selectable and have **Copy hash / Copy target**
  buttons. **Clear stats** is available when stopped. **Copy log / Clear log**
  work independently, including while mining. The rolling log is bounded.
- The connection strip distinguishes **Connecting**, **Authorizing**,
  **Authorized / waiting for work**, **Mining**, **Stopped** and **Error**.
  Errors show **Retry Solo**; retry still requires confirmation and is never
  automatic. "Address checked" only means checksum-valid, not ownership or
  a connection to your wallet.
- CPU, GPU and combined hash rates use actual counter differences over each
  sampling interval (about one second), not lifetime averages. The sparkline
  keeps the last 60 samples, auto-scales vertically, and starts empty.
  Stop zeros live speeds but preserves the session graph; Clear stats/new
  sessions reset it. Session elapsed time and total hashes are separate.
  The dashboard also shows a live **RUNNING NONCE** field while hashing.
- Shares show **accepted / rejected / pending** acknowledgements; these are
  not payments. The main dashboard shows explicit **submissions**, total
  **responses**, accepted/rejected counts, and pending or unconfirmed items.
  Submission IDs match each response to its original request; the log shows
  response time and any rejection reason supplied by the service.
  A dedicated **BLOCK WIN STATUS** marks a candidate as waiting, unconfirmed,
  rejected, or accepted by the service. A candidate also requests a Windows
  notification and alert sound, which Windows may suppress. A network-target
  candidate is recorded as soon as the worker detects it, before submission.
  Its hash, nonce, job and reward address are written to communications history;
  if saving fails, the app warns you and still attempts submission. Candidates
  found during a work change are retained and submitted, though the pool may
  reject stale work. A failed or interrupted send is shown as delivery unknown.
  Service acceptance is not network confirmation or a payout: verify
  independently on a block explorer.
  Outstanding responses after stop/error are **unconfirmed**, not assumed
  rejected or accepted. Hardware controls explain that you must stop to
  change settings.
- The always-visible **Finds** panel lists up to 200 recent submissions from
  the current solo session, newest first, with pool response and rejection
  reason if available. Recorded possible blocks and their chain status appear
  ahead of the share list. Scroll the panel to inspect older entries.
  Earlier events remain in communications history, subject to the history
  errors described below. A possible block is a hash meeting the network
  target, not proof that the block was accepted or paid.
- **Monitor / history** opens a local worker list and a CPU + GPU hash-rate
  history chart (last hour, 24 hours, or 30 days). Finds remain visible. CPU
  workers are individual threads; the GPU is one aggregate worker. Rates are
  based on completed work reported by this app, not pool-wide worker data.
  Blank chart intervals mean no sample, not zero activity. Offline demo work
  is not recorded.
- While solo mining, history is sampled after approximately one second, then
  about once a minute, with a final partial sample when stopping. CSV files are
  saved in `mining-history` beside the executable and reloaded on startup; the
  activity log shows the location. The chart and export include the latest
  30 days. Older daily files are removed once the entire UTC day has expired,
  so the cutoff day's older entries may remain on disk until the next day.
  **Export CSV** saves UTC epoch time, CPU and GPU H/s, CPU worker count,
  and session accepted/rejected/pending shares and possible-block counts.
  Export does not include wallet addresses. Storage or export errors are
  reported; a second app instance cannot write the same history.
- During solo mining, a worker with no reported hash progress for 60 seconds,
  a solo error, or a possible block produces an activity-log entry and requests
  a Windows notification and sound. No progress is a warning, not proof of
  failure; work can be delayed. Windows settings may suppress notifications.
  The app does not restart workers or report pool-wide workers, payouts, or
  profits.
- **Temperature / power** shows measured NVIDIA GPU temperatures and GPU
  power from the installed NVIDIA driver when available. GPU power is not
  whole-PC or wall power. Unsupported sensors show unavailable, not zero.
  Optional **Use Libre sensors** reads CPU and supported GPU temperature and
  power from [Libre Hardware Monitor](https://github.com/LibreHardwareMonitor/LibreHardwareMonitor)
  after you enable its web server on `127.0.0.1:8085` without authentication.
  Enable the adapter in the app only when wanted; it uses the read-only
  `/metrics` endpoint. Libre's server also exposes control functions, so bind
  it to localhost only, never the public network. Sensor values depend on
  the hardware and permissions; absent or failed readings remain unavailable.
- **Remote rigs** can be added or removed later in **Monitor / history**.
  Enter an IPv4 address and the read-only cgminer-compatible API port (default
  4028) for a device you own or administer. The app saves the list locally and
  checks it roughly every 30 seconds using only `summary` and `devs`; it never
  changes remote miners. It shows reported rates, shares and available device
  readings, plus the age of the last check, and alerts on connection failure.
  Different firmware may expose different fields or not support this API.
  An instance of this app does not itself expose a remote API. The
  [cgminer API](https://github.com/ckolivas/cgminer/blob/master/API-README)
  uses unauthenticated, unencrypted TCP: use only a trusted LAN or VPN and
  configure read-only access on the rig. Do not expose the port to the internet.
  Rig settings are saved beside local history; that history chart and CSV do
  not include remote or temperature/power samples.
- **Chain check: off** enables the opt-in check after confirmation. It sends candidate block hashes and your
  public IP to mempool.space. For candidates whose session reward address is
  known, it requests the public block header, coinbase transaction ID, raw
  coinbase transaction and Merkle proof. The app hashes the header and raw
  transaction, verifies the coinbase's Merkle inclusion against that header,
  decodes your address locally, and compares it with the raw output locking
  scripts (not an explorer-supplied address label). It never sends your
  configured address or wallet secrets to the explorer. Checks
  are scheduled about once per minute per candidate, subject to network delays
  and the number of candidates; a request already in progress may finish after
  switching it off. Candidate hashes recorded in communications history are
  reloaded on startup; their explorer results are refreshed only while enabled.
  Their earlier reward address was not stored, so those older candidates get
  chain status only and are explicitly left without coinbase-address verification.
  For new candidates, the session's public reward address is saved with the
  candidate hash in the local communications history so it survives restarts;
  later address edits or sessions do not silently change the comparison target.
  If saving history fails, the app warns that events may be missing.
  The displayed local check time identifies the age of an explorer report.
  Not found is not proof of rejection; an error is not a chain result; a
  previously included block can leave the best chain in a reorganization.
  HTTP errors, malformed or unavailable transaction data, and reorgs do not
  count as an address match or mismatch. Explorer information is third-party
  reporting, not independent validation: the explorer supplies the header,
  Merkle proof and best-chain status; this app is not a full node and does not
  independently validate proof of work or the entire chain.
- For a block in the reported best chain, **later blocks / 100** is a
  conservative coinbase-maturity waiting indicator, not 100 mining attempts
  or a race ranking. It counts blocks after the candidate, not the candidate
  itself. When the session reward address is known, the check reports whether
  the explorer-reported raw coinbase transaction contains output script(s) for
  that address, with its transaction ID and Merkle inclusion checked against
  the explorer-reported header, and the total BTC value of matching outputs.
  A zero-value matching output is explicitly identified as not a reward.
  A mismatch means no matching output was shown in that coinbase; it does not
  establish rejection or any alternative payout. A match verifies only the
  public coinbase output data reported by the explorer. It
  does not prove that the configured address belongs to you, that your wallet
  received or can spend the coins, or that a third-party explorer is correct.
  At 100/100, maturity is only a waiting indicator; the wallet and chain still
  need independent verification.
- **Comms**, above the activity log, shows actual bytes sent and received,
  time since the last received bytes, and jobs started. Sent bytes only mean
  the local socket accepted them; a service response is separate evidence.
  At CPU/GPU speeds a long wait for a share is normal even when jobs and
  network traffic are arriving.
- Solo communication events are appended with local date and time to
  `communications.log` beside the executable. Its location appears in the
  activity log at startup. The file persists across runs and is not erased by
  **Clear log**; it grows until manually managed. It records protocol events,
  not raw authorization requests or wallet secrets, but service-supplied
  messages can contain information you may not want to share. Saving failures
  are reported in the dashboard and activity log; affected events can be
  missing even if saving later resumes. Events not yet processed by the UI
  may be lost if the application terminates unexpectedly; an overflowing
  event queue is reported as an incomplete history.

### Connection, privacy, and service trust

The fixed endpoint is `stratum.ckpool.org:3333`, as documented at
[solo.ckpool.org](https://solo.ckpool.org/). Your public receive address is the
Stratum username; `x` is a dummy password, not your wallet password.

The service states a **2% fee if a block is found**; check its current terms.
This app has no developer donation or second payout address.
CKPool explicitly discourages CPU mining because the chance of a block is
unrealistic.

This implementation uses **unencrypted Stratum V1 TCP**, not TLS or Stratum V2.
The service sees your IP and public payout address; network observers can see
traffic and an active attacker could tamper with work. You trust the service
to supply honest block templates, include the correct reward destination,
and broadcast successful work. This app checks work format/targets, but is
not an independent validating Bitcoin node or a full payout auditor.
For each proposed pool job, it reconstructs the coinbase using that job's
extranonces and verifies that at least one positive-value output script matches
the selected receiving address. It sums all matching outputs and logs the
amount in satoshis. A missing or malformed matching output makes the job
invalid, so it is not allowed to replace current work. This checks only the
proposed coinbase: it does not certify the pool's fee fairness, network
acceptance, address ownership, or an actual payout. Use an address you own.
It does not follow server-requested redirects to other endpoints.

Mining needs outbound TCP port 3333; optional explorer checks use outbound
HTTPS. Do not disable your firewall or open inbound/router ports.
Connection/protocol errors are shown in the log.

## Demo features

- Correct SHA-256d over an 80-byte header.
- Demo difficulty slider (8-56 leading zero bits) or comparison against entered
  `nBits`; neither offline mode connects to Bitcoin or pays rewards.
- Multi-core demo search with a 64-bit search index. Demo nonce rollover
  perturbs the merkle-root bytes for practice only. Solo mining instead changes
  the coinbase extranonce and recomputes the actual merkle root.
- **Verify Genesis** reproduces the canonical Bitcoin genesis hash. This tests
  hash calculation, not ownership or entitlement to its historical reward.
- Live hash rate, totals, elapsed time, best hash, nonce, and log.
- **F1** guided tour and **Help > Receiving address** for instructions.

The header fields and difficulty slider are for offline demos only. Solo
mining ignores those fields and uses service-supplied work/targets. Solo
hashing uses your selected number of below-normal-priority CPU workers, an
optional GPU worker, or both. It does not control an ASIC. The payout address,
hardware selection and demo controls
cannot be changed during a solo session, but Stop & clear is always available.

## CPU/GPU selection and utilization

- **CPU threads** selects the number of hashing workers, not a CPU-percent cap.
  The default is half your logical processors; choosing fewer leaves more CPU
  capacity for other apps. The separate network coordinator keeps receiving jobs
  and acknowledgements while hashing workers run.
- **Use GPU** enables real SHA-256d compute-shader hashing through Direct3D 11
  DirectCompute, not rendering or a placeholder checkbox. The adapter list
  contains compatible hardware devices; software rendering is excluded.
  NVIDIA is selected by default when available. No CUDA toolkit is required.
  GPU mining is off until you explicitly enable it. Each GPU batch reuses the
  header's first SHA-256 compression state, selects the best hash and checks
  the share and network targets on the GPU. Only the best hash and qualifying
  candidates are returned to the CPU, which independently verifies them.
  Candidate overflow is handled by splitting and rechecking the batch rather
  than dropping results. This does not predict
  winning hashes or change the probability of an individual hash.
- **Solo nonce start** lets real solo mode begin each new job at either a
  random nonce or a fixed decimal nonce you provide. This applies to solo
  Stratum work only; these choices and the experimental modes are grouped
  together under **Mining options**. Demo and solo remain separate. A local
  `nonce_registry.db` is a legacy reference, not a list of forbidden nonces.
  Historical use never reserves a nonce on a different header. Fixed starts
  now use the exact number entered, including previously listed numbers.
- **Mining options** adds two optional experimental starting-number methods:
  **Historical genesis nonce** starts with the public nonce used in Bitcoin's
  genesis block (2083236893); **Clock-derived start** mixes the current system
  time into a 32-bit number for each job and rollover. The generated start for
  each new job is recorded in the activity log. These are selection methods,
  not predictions: neither is known to improve the chance per hash, and a
  nonce that succeeded for an old header is not a winning nonce for a new one.
  None of these modes excludes old nonces.
- **History-ranked A/B (research)** is an opt-in third experiment. It learns a
  frequency ordering of 256 high-byte nonce ranges from the oldest 75% of up
  to 65,536 recent verified headers. The newest 25% are held out; their
  top-quarter coverage is displayed as a historical diagnostic only. This
  metric and the computed Pearson statistic are not cryptanalytic evidence.
  Historical winners reflect miners' selection policies and survivorship.
  Fresh headers alternate between that learned ordering and a shuffled-bin
  control, with a randomized starting arm and within-bin offset. Both use
  the same optimized CPU/GPU hash pipeline, exact share/network targets and
  disjoint batches, and always cover all 2^32 nonces before extranonce rollover
  if a replacement job does not arrive first. The ordinary full-cycle toggle
  is checked and disabled for this mode; leaving it restores the ordinary
  mode's previous full-cycle preference.
  The drawer displays completed hashes, locally qualifying hits, summed worker
  time (not wall time), and expected hits using `(T+1)/2^256`, where T is the
  larger qualifying target for each batch. These are exploratory counters,
  not pool acknowledgements or an unbiased proof of improvement. Model
  training and synchronization cost are outside worker-time counters; overall
  dashboard H/s includes normal scheduling overhead. Refreshed data changes
  the model only on the next mining start. No predictive advantage is claimed.
  Model provenance and cumulative A/B counters are recorded in communications
  history at startup, about once a minute, and when stopping.
  Unlike nonce-distance/MAE, fresh-header target hit rates measure the actual
  event of interest; small samples and multiple comparisons still prove nothing.
  Optionally select **Run A/B simultaneously** to split workers between
  history-ranked work and a random-start sequential full-cycle control at
  the same time. Selecting it automatically selects History-ranked A/B;
  choosing a different nonce mode turns it off. It requires at least two
  workers (two CPU threads, or one
  CPU thread and a GPU). The two arms use separate extranonce headers, so
  they cannot duplicate each other's work. Worker assignments swap on each
  replacement job, but unequal CPU/GPU speeds and an odd worker count can
  still make comparisons uneven. The optional solver uses another separate
  header. This option does not increase total hashing capacity or establish
  better odds.

### Parallel SHA-256d solver research

Select **History-ranked A/B** and **Parallel solver experiment** to run an
optional Z3 search alongside normal mining. This is research, not a practical
speedup: even a two-nonce nontrivial search exceeded the resource limit in
testing. `unknown` and a timeout do not mean a solution exists or does not.
The extra process uses CPU and memory and can reduce normal mining throughput.

The experiment requires Python on PATH, `sha256d_solver.py` beside the
executable, and the optional Z3 package (tested with
`python -m pip install z3-solver==4.15.4.0`). The preview build copies the
script beside the preview executable. Failure to start or run the solver stops
the mining session with an error; it never silently switches modes.

For each new pool job the solver gets a separate extranonce and one
65,536-nonce range from the history model's highest-ranked bin. It models the
complete double-SHA-256 and the easier of the share and network targets.
The solver check has a one-second limit, and the entire child process has a
five-second wall-clock limit, plus termination cleanup. Replaced jobs and Stop
cancel the child. Any candidate is independently hashed and target-checked on
the CPU, then follows the normal submission and response path. Status is
recorded in the activity and communications logs.

Solver work is **not** included in normal hash counts or A/B counters. The
parallel process may affect both arms' performance, so A/B measurements with
it enabled should not be compared directly to runs without it. Neither this
experiment nor historical ordering has a demonstrated predictive advantage.
The standalone script also accepts offline inputs; run
`python sha256d_solver.py --help` for details.

### Local winning-header database

**Mining options / Sync headers** builds `winning-history.sqlite` beside the
executable using Windows' system SQLite library. It stores indexed heights and
the complete 80-byte headers; hashes, previous hashes, nonces, nBits and exact
targets are derived from those bytes when queried. **Look up header** queries
a height and rechecks its SHA-256d/proof of work locally.

Bootstrap uses public Bitcoin Core REST batches (up to 2,000 headers) from
`bitcoin-rest.bitcoin.ninja`, anchored to a height/hash observed over HTTPS at
`blockstream.info`. No address or wallet data is sent. The source and observation
time are stored in the database. The downloader resumes `winning-headers.bin`,
handles reorgs by finding a common ancestor, and validates mainnet genesis,
hash linkage, proof of work, the exact 2,016-block difficulty-retarget rules and
median-time-past before atomically committing. Cancel, corruption, source
disagreement or storage failures leave the previous committed snapshot intact.
This is header validation anchored to external services, **not** full
transaction/consensus validation, a proof of current best-chain selection, or
a full Bitcoin node. The display says snapshot rather than asserting live
consensus. An explorer behind the stored snapshot is reported, not silently
used to discard history.
The target/retarget comparison follows
[Bitcoin Core's proof-of-work implementation](https://github.com/bitcoin/bitcoin/blob/master/src/pow.cpp);
statistical diagnostics are not a substitute for
[cryptanalysis](https://csrc.nist.gov/pubs/sp/800/22/r1/upd1/final).

**Auto sync / 10 min** refreshes an existing dataset while the app runs; an
empty database requires the first explicit Sync or Import. Disable it for
manual-only updates. Synchronization runs separately from mining, reports
progress/errors, and is cancellable between bounded network operations.
**Import headers** accepts concatenated raw 80-byte headers from genesis and
checks the final height against Blockstream before importing; the library also
supports a manually supplied trusted tip for offline imports. A few imported
headers are never described as all history. The experiment requires at least
1,024 verified rows and refuses to silently fall back without them.

The reference database never decides validity of new mining work: that always
uses the current job's actual header and targets. Previous winning hashes
cannot be submitted as solutions for a different header.

### Work allocation
- Two independent work options are off by default. **Full nonce cycle before
  rollover** wraps through the remaining nonce values before changing the
  extranonce, instead of immediately rolling it on reaching the upper limit.
  Workers already use non-overlapping batches in either mode. **Quick switch to
  new work** uses smaller CPU and GPU batches (256 CPU / 4,096 GPU rather than
  4,096 CPU / 16,384 GPU), potentially reducing work spent on an old job after
  a replacement arrives, but extra overhead may lower throughput. Neither
  option improves the probability of an individual hash.
  Stop mining to change these settings. The selected settings are shown in the
  real-mining confirmation.
- CPU and GPU workers claim disjoint nonce batches. Rollover rebuilds the
  coinbase and merkle root with a new extranonce; replacement jobs invalidate
  queued old candidates. GPU initialization tests hashes against the CPU;
  every GPU share candidate is CPU-verified before submission. GPU errors stop
  the session visibly instead of silently switching back to CPU.
- The usage readout updates once per second. **App CPU (whole PC)** is this
  process's CPU time divided by total logical-processor capacity. **App GPU
  busiest engine** is this process's busiest Windows GPU-engine utilization,
  across adapters, not total system GPU usage or a percentage of CUDA cores.
  Other apps' load is not included. Missing counters or inactive engines are
  shown explicitly rather than displaying made-up percentages. Task Manager's
  default 3D graph may differ from the compute engine.
- There is no GPU percentage/power limiter. GPU dispatches are bounded for
  responsiveness, but sustained mining still causes load, heat and electricity
  use. Stop/Escape ends all workers. The hardware selectors apply only to solo
  mining; the offline demo remains CPU-only.

## Build

Requires Windows, a C++17 compiler and Windows SDK headers including
`winsqlite/winsqlite3.h` (verified with MSVC Build Tools).
No third-party packages are required. Close the app before replacing its executable,
or build an isolated candidate without touching the running original:

```bat
build.bat
:: Keep the current root executable running:
build.bat --preview
```

The preview executable is `preview\BitcoinMiner.exe`, with its own database,
logs and mining history. Launch it separately; it never replaces or stops the
original automatically. Mining still requires explicit confirmation.

Manual builds (MinGW needs compatible SQLite SDK declarations as well):

```bat
:: MSVC Developer Command Prompt
cl /EHsc /O2 /std:c++17 main.cpp /Fe:BitcoinMiner.exe /link user32.lib gdi32.lib comctl32.lib shell32.lib advapi32.lib ws2_32.lib uxtheme.lib comdlg32.lib d3d11.lib dxgi.lib d3dcompiler.lib pdh.lib gdiplus.lib dwmapi.lib

:: MinGW-w64
g++ -O2 -std=c++17 main.cpp -o BitcoinMiner.exe -lcomctl32 -lgdi32 -luser32 -lshell32 -ladvapi32 -lws2_32 -luxtheme -lcomdlg32 -ld3d11 -ldxgi -ld3dcompiler -lpdh -lgdiplus -ldwmapi -lwinhttp -mwindows -municode -static
```

## Tests

Run from an MSVC Developer Command Prompt:

```bat
cl /EHsc /O2 /std:c++17 test_genesis.cpp /Fe:test_genesis.exe
cl /EHsc /O2 /std:c++17 test_stratum.cpp /Fe:test_stratum.exe /link ws2_32.lib
cl /EHsc /O2 /std:c++17 test_gpu.cpp /Fe:test_gpu.exe
cl /EHsc /O2 /std:c++17 test_ui.cpp /Fe:test_ui.exe /link /subsystem:console user32.lib gdi32.lib comctl32.lib shell32.lib advapi32.lib ws2_32.lib uxtheme.lib comdlg32.lib
cl /EHsc /O2 /std:c++17 test_winning_history.cpp /Fe:test_winning_history.exe
test_genesis.exe
test_stratum.exe
test_gpu.exe
test_ui.exe
mkdir header-test-scratch
test_winning_history.exe header-test-scratch
```

The genesis suite covers hash/address vectors, known blocks, targets and a demo
nonce search. The Stratum suite covers a million-byte SHA vector, exact share
targets, malformed input, independent coinbase/merkle/header fixtures, real
genesis reconstruction, extranonce handling, submission encoding, and local
loopback-service integration (fragmented messages, authorization, valid share
submission, acknowledgements, job replacement, errors, disconnect, Stop, restart).
Tests do not send a user's address to a public service or perform live mining.
The explicit diagnostic `test_ui --ckpool-live <public-address>` is an exception:
it reads that address's actual public CKPool stats over native WinHTTP without
mining or opening a browser. Do not supply private keys or wallet secrets.
An accepted mock share is not evidence of a real block or payment.
Header-history tests cover real genesis/retarget vectors, atomic imports,
corrupt/truncated inputs, cancellation, provenance, reorgs and persistence.
An optional `live` argument checks a bounded public-header download, never a
wallet address or mining submission. Protocol tests also cover the learned
ordering/control's complete nonce coverage, held-out isolation, exact candidate
hashes, out-of-order acknowledgements and malformed results remaining unknown.
Hardware tests perform only bounded local hashing: GPU vectors against the CPU,
parallel nonce allocation, GPU-only and mixed CPU/GPU mock sessions, worker
shutdown, and actual process utilization counters. They never mine public work.
The native UI suite exercises address/request paste, invalid/oversized input,
clipboard address invalidation and refresh,
clear/undo/copy, Tab/Enter/Escape/Ctrl+A, 100-200% DPI layouts, scrolling,
demo completion/reset/stop, consent cancellation, Stop & clear confirmation,
technical drawer, CPU preset selection, separate interval rates, bounded graph,
connection/retry states, and automatic unlock after a local mock authorization rejection. It briefly
uses the Windows clipboard and restores its previous Unicode text afterward
(non-text clipboard formats are not restored).

## Files

| File | Purpose |
| ---- | ------- |
| `main.cpp` | Win32 GUI, offline demonstration and solo controls |
| `dashboard_draw.h` | Antialiased rounded surfaces, hardware illustrations, gauges and sparkline |
| `sha256.h` | SHA-256 / double-SHA-256 and demo helpers |
| `bitcoin_address.h` | Mainnet address checksum/format checks |
| `stratum.h` | Bounded JSON parsing, jobs, targets, coinbase/merkle/header building |
| `solo_miner.h` | Interruptible networking, solo hashing and submission lifecycle |
| `chain_lookup.h` | Opt-in explorer checks, raw coinbase output and Merkle verification |
| `test_genesis.cpp` | Hash, address and offline mining tests |
| `test_stratum.cpp` | Protocol vectors and local mock-service integration |
| `test_chain_lookup.cpp` | Explorer response, raw coinbase, address-script and Merkle tests |
| `test_ui.cpp` | Native UI/address/keyboard/layout/recovery regression tests |
| `solo_work.h` | Parallel CPU/GPU work allocation and verified candidate queue |
| `gpu_miner.h` | DirectCompute SHA-256d backend and hardware self-tests |
| `resource_usage.h` | Process CPU and Windows GPU-engine utilization |
| `test_gpu.cpp` | Hardware SHA-256d correctness and bounded throughput tests |
| `winning_history.h` | SQLite winning-header snapshots, validation and resumable HTTPS synchronization |
| `nonce_model.h` | Experimental histogram ranking, full-cycle allocation and A/B diagnostics |
| `test_winning_history.cpp` | Header database, validation, provenance, reorg and persistence tests |
| `build.bat` | MSVC / MinGW-w64 build script |
