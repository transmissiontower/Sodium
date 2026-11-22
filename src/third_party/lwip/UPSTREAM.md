# lwIP source

This is the source subset used by Sodium from lwIP 2.2.0, tag
`STABLE-2_2_0_RELEASE`, commit `0a0452b2c39bdd91e252aef045c115f88f6ca773`.

The source is licensed under the 3-clause BSD license in `COPYING`. Sodium
uses the upstream IPv4, Ethernet, ARP, ICMP, UDP, DHCP, and TCP core with
`NO_SYS=1`; local port code is in `src/kernel/net`.
