# FortisWire roadmap

## Privacy

Research how much an observer can learn from an encrypted FortisWire connection. Preserve the kernel gateway and AEGIS-128L as the baseline. Document what remains visible under each threat model. No profile can guarantee that a tunnel is undetectable.

### Current observations

- The [managed DTLS handshake](vpn/include/aegis_lab.hpp) advertises a private extension. The [kernel gateway](kernel/gateway.h) uses a dedicated record format. Both expose protocol metadata.
- Variable packet lengths, timing and connection duration can reveal traffic patterns even when payloads are encrypted. The public gateway address remains visible to an observer on the path.
- Verify DNS and IPv6 handling during normal operation, network changes, gateway failover and reconnection. Treat leak protection as a separate property from resistance to traffic analysis.

### Research phases

- [ ] **1. Define the privacy threat model.** Identify observers, their capabilities, the information to protect and unavoidable exposure.
- [ ] **2. Audit metadata.** Inventory observable fields and traffic patterns during authentication, data transfer, key renewal and disconnect.
- [ ] **3. Evaluate standard transports.** Compare the current design with QUIC and HTTP UDP proxying for privacy, interoperability and operational cost.
- [ ] **4. Study packet-length privacy.** Quantify how much padding reduces length leakage and measure bandwidth and MTU costs.
- [ ] **5. Measure traffic-analysis resistance.** Use controlled, labelled traces and held-out workloads. Report detection rates, false positives, confidence intervals and limitations.
- [ ] **6. Test leak protection.** Verify DNS, IPv4 and IPv6 behaviour during failures, network switching, reconnection and node replacement.
- [ ] **7. Benchmark trade-offs.** Measure throughput, latency, CPU, memory, bandwidth and battery consumption under matched workloads. Identify the client platform and gateway implementation in every result.
- [ ] **8. Obtain independent review.** Request cryptographic and privacy reviews, resolve findings and repeat the relevant tests before release.

### Candidate client profiles

| Profile | Research objective |
| --- | --- |
| Performance | Establish the throughput and resource-use baseline. |
| Balanced | Reduce measurable metadata exposure within tested performance and battery budgets. Consider as the default only after qualification. |
| Privacy | Prioritise metadata protection and disclose the measured resource costs. |

### Publication and references

- [ ] Extend the paper with reproducible experiments covering throughput and latency, CPU and memory efficiency, cryptographic security, and metadata privacy. Separate observed results from design goals.

Reading list includes [OpenVPN Is Open to VPN Fingerprinting, USENIX Security 2022](https://www.usenix.org/conference/usenixsecurity22/presentation/xue-diwen), [RFC 9000 §21.14, QUIC traffic analysis](https://www.rfc-editor.org/rfc/rfc9000.html#section-21.14) and [RFC 9298, Proxying UDP in HTTP](https://www.rfc-editor.org/rfc/rfc9298.html).
