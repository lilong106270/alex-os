/* Generated from geph5's official default-config.yaml (the same
   template the official app ships), comments stripped. The supervisor
   assembles the guest config as PRE + cache path + MID + secret key +
   POST and writes it to /GEPH5.YML at every start. Broker endpoints
   and keys below are Geph's published defaults, not user data. */
#ifndef GEPH_YAML_H
#define GEPH_YAML_H
static const char GEPH_YAML_PRE[] =
    "socks5_listen: 127.0.0.1:9909\n"
    "http_proxy_listen: 127.0.0.1:9910\n"
    "pac_listen: 127.0.0.1:12223\n"
    "control_listen: 127.0.0.1:28081\n"
    "exit_constraint: auto\n"
    "allow_direct: false\n"
    "cache: ";
static const char GEPH_YAML_MID[] =
    "\n"
    "broker:\n"
    "  priority_race:\n"
    "    1500:\n"
    "      aws_lambda:\n"
    "        function_name: geph-lambda-bouncer\n"
    "        region: us-east-1\n"
    "        obfs_key: \"855MJGAMB58MCPJBB97NADJ36D64WM2T:C4TN2M1H68VNMRVCCH57GDV2C5VN6V3RB8QMWP235D0P4RT2ACV7GVTRCHX3EC37\"\n"
    "    1000:\n"
    "      fronted:\n"
    "        front: https://gcore.com/\n"
    "        host: broker-gcore.geph.io\n"
    "    0:\n"
    "      fronted:\n"
    "        front: https://fonts.bunny.net/\n"
    "        host: geph-broker-d5ff98b7.b-cdn.net\n"
    "    500:\n"
    "     fronted:\n"
    "       front: https://www.cdn77.com/\n"
    "       host: 1826209743.rsc.cdn77.org\n"
    "tunneled_broker:\n"
    "  direct: https://broker.geph.io\n"
    "broker_keys:\n"
    "  master: 88c1d2d4197bed815b01a22cadfc6c35aa246dddb553682037a118aebfaa3954\n"
    "  mizaru_free: 0558216cbab7a9c46f298f4c26e171add9af87d0694988b8a8fe52ee932aa754\n"
    "  mizaru_plus: cf6f58868c6d9459b3a63bc2bd86165631b3e916bad7f62b578cd9614e0bcb3b\n"
    "  mizaru_bw: 3082010a0282010100d0ae53a794ea37bf2e100cb3a872177ec6c11e8375fdcbf92960ce0293465674eb1426a1841b7622a58979a5ff3f8aa2301a621545e9b90bb39d1a6bfda19d6ca1aae74a3192ddfd2b9558eb652c3c2c22f42bdde272852fb67d93cae5846213512c474bf799844aee019bf718f6fa64223be06364459fc8dec66796b141d450d730c4fffe1cac7df8f05591560afa44bcf274f6c0e2303b39c21ab09d19b459ee594512b8341f3d407c026e2509f42c6d89f82f6a3a36fd5c05ad423cd99ad39089403eb9122ea60ef6648afff65438e8e26ce41fa55b9b18741965c77a627bae947bd38fc345e9adab42d6c458f6e194e4232cfd3f04924d5a5e932fe769610203010001\n"
    "port_forward: []\n"
    "spoof_dns: false\n"
    "passthrough_china: false\n"
    "dry_run: false\n"
    "credentials:\n"
    "  secret: \"";
static const char GEPH_YAML_POST[] =
    "\"\n"
    "sess_metadata: {}\n"
    "task_limit: null\n";
#endif
