# NetBlocks + DPDK client/server test
TODO:Rewrite in English later

WSL2 / Ubuntu 22.04 / DPDK 21.11.9で確認した、生成プロトコルを使う
client/serverのPCAP再生テストです。root権限や実NICは不要です。

## 実行

リポジトリのルートで：

```bash
bash test/test_simple_dpdk/run_pcap_test.sh
```

スクリプトは`make simple_test_dpdk`を実行し、利用可能なCPUを1個選びます。
必要なら`DPDK_TEST_CPU=0 bash test/test_simple_dpdk/run_pcap_test.sh`で指定できます。
Python 3、ripgrep、pkg-config、C/C++ビルド環境、DPDK開発パッケージが必要です。
初回はNetBlocks/BuildItの通常のビルド準備も必要です。

期待する結果：

```text
Received = Hello from client
Received = Hello from server
PASS: server and client received the expected messages (PCAP replay)
Logs and PCAP files: /tmp/netblocks-dpdk-echo.XXXXXX
```

毎回別の一時ディレクトリを作り、build.log、record.log、server.log、client.logと
3個のPCAPを残します。受信内容が異なる、受信できない、ビルド失敗の場合は非ゼロで終了します。

## 何を確認するか

1. clientを記録モードで起動し、生成プロトコルの要求をclient.pcapへ保存。
2. serverを起動し、そのPCAPを受信。メッセージを検証し、返信をserver.pcapへ保存。
3. 新しいclientを起動し、server.pcapを受信。返信のメッセージを検証。

経路は`nb__send()`→生成プロトコル→DPDK transport→PCAP→
DPDK transport→`nb__main_loop_step()`→受信コールバック→`nb__read()`です。

これはファイルを介した順次再生で、同時稼働する2プロセスの通信ではありません。
最後のclientは新しいプロセスなので、同じ接続が継続するリアルタイム往復や、
ACK・再送の全ライフサイクルを検証したものではありません。
実NICの性能も測定していません。

## 手動で実行する場合

```bash
cd /home/kobas/research/net-blocks
make simple_test_dpdk
mkdir -p /tmp/nb-dpdk-manual

NB_DPDK_RECORD_ONLY=1 ./build/test/simple_dpdk_client \
  -l 0 --no-huge --no-pci --no-shconf --no-telemetry -m 256 \
  --vdev='net_pcap0,tx_pcap=/tmp/nb-dpdk-manual/client.pcap'

./build/test/simple_dpdk_server \
  -l 0 --no-huge --no-pci --no-shconf --no-telemetry -m 256 \
  --vdev='net_pcap0,rx_pcap=/tmp/nb-dpdk-manual/client.pcap,tx_pcap=/tmp/nb-dpdk-manual/server.pcap'

./build/test/simple_dpdk_client \
  -l 0 --no-huge --no-pci --no-shconf --no-telemetry -m 256 \
  --vdev='net_pcap0,rx_pcap=/tmp/nb-dpdk-manual/server.pcap,tx_pcap=/tmp/nb-dpdk-manual/client-final.pcap'
```

通常モードは期待するメッセージを受信すると正常終了し、5秒受信できなければ失敗します。
`NB_DPDK_RECORD_ONLY`を設定すると約0.5秒で記録を終えます。
終了時は`nb__destablish()`と`nb__dpdk_deinit()`を呼び、PCAPを閉じます。
PCAPの各バイト列はNetBlocksの生成レイアウトに従い、標準Ethernetヘッダーとは限りません。
以前の「宛先MACを99へ変更する」check_pcap.pyは、このテストの判定には使用しません。

## PCAPを使う理由

PCAPファイルはDPDKの必須要件ではありません。今回のテストでは、入力と出力を
保存して再現しやすくするために使っています。

| 利点 | 確認できること |
| --- | --- |
| 入力を固定できる | 同じパケットで繰り返し実行できる |
| 出力を保存できる | パケット数や全バイトを比較できる |
| 仮想インターフェースの設定が不要 | 管理権限なしで送受信処理を検証できる |
| clientとserverを順番に動かせる | 生成・送信・受信の問題を切り分けやすい |

一方、今回の順次再生では、同時通信のタイミング、同じ接続でのACKや再送、
実ネットワーク上での到達を確認できません。

PCAPファイルとPCAP PMDは別です。PCAP PMDはlibpcapを使うドライバで、
`rx_pcap` / `tx_pcap`ならファイル、`iface`などならLinuxインターフェースを
入出力にできます。ファイルを使わなくてもPCAP PMDを利用できます。

## ファイルを使わない方式：veth + AF_PACKET PMD（未検証）

clientとserverを同時に動かす次の方法として、Linuxのvethペアを使えます。
vethは仮想LANケーブルの両端に相当します。

```text
client → DPDK → nb-client ⇄ nb-server → DPDK → server
```

AF_PACKET PMDはLinuxカーネルのインターフェースを通して送受信します。
PCAPファイルとlibpcapを通信経路に使わずに動かせますが、実NICをDPDKで
直接制御する方式とは異なり、カーネルを経由します。

### 仮想インターフェースの準備

以下は構成の準備手順です。現在の生成プロトコルを含めた通信成功は未確認です。
既存の`nb-client` / `nb-server`がない環境で実行してください。

```bash
sudo ip link add nb-client type veth peer name nb-server
sudo ip link set nb-client up
sudo ip link set nb-server up
ip link show nb-client
ip link show nb-server
```

インターフェース作成には通常CAP_NET_ADMIN、AF_PACKETのソケット作成には
CAP_NET_RAWが必要です。学習環境ではsudoでの実行を想定します。
IPアドレスはDPDKからのEthernetフレーム送受信だけなら必要ありません。

### DPDKへの指定

既存のEALオプションに対し、PCAPファイルの`--vdev`指定を次へ置き換えます。
各プロセスには1ポートずつ渡します。

```bash
# client側
--vdev='net_af_packet0,iface=nb-client'

# server側
--vdev='net_af_packet0,iface=nb-server'
```

これはデバイスの指定例であり、現在のアプリで通信成功を確認した起動コマンドではありません。
両プロセスを同時に動かす際は、次の点を確認する必要があります。

- 現在の生成パケットがEthernetの形式になっているか。宛先MAC、送信元MAC、
  EtherTypeと受信フィルタを合わせる。必要ならEthernet互換の生成設定やカプセル化を追加する。
- EALの共有設定やmempool名が衝突しない独立したプロセス構成にする。
  `--no-shconf`、`--no-telemetry`や、必要に応じた`--file-prefix`を確認する。
- serverを起動して受信準備ができてからclientを起動する。
  現在のアプリは5秒でタイムアウトするため、手動操作では起動間隔に注意する。
- 同時実行するアプリのCPU割り当て、短いフレームや余分な受信データの扱いを確認する。

テストを終え、作成したペアが不要になったら次で削除します。
片側を削除すると、対になるインターフェースも削除されます。

```bash
sudo ip link delete nb-client
```

### 公式資料

- [AF_PACKET PMD（DPDK 21.11）](https://doc.dpdk.org/guides-21.11/nics/af_packet.html)
- [PCAP / ring PMD（DPDK 21.11）](https://doc.dpdk.org/guides-21.11/nics/pcap_ring.html)
