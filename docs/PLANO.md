# VEXZORD — plano de melhoria

> Uso educacional e testes de segurança **autorizados** apenas (lab/redes próprias ou com permissão explícita).
> Código próprio; qualquer reutilização de terceiros respeita a licença e mantém créditos/atribuições.

Estado atual (2026-12-09): firmware único em `vexzord/vexzord.ino` (~6.800 linhas) +
`vexzord/templates.h`, README visual com screenshots SVG em `media/`, build no CI
(`.github/workflows/build.yml`, arduino-cli + ESP32-S3). Já tem Evil Portal/Evil Twin,
WPA capture, WiFi Duck (USB/BLE), BLE Spam/GATT Clone, Recon Suite (14 ferramentas),
dashboard web `/admin` em 4 abas, mascote reativo e animações de boot/menu.

## Frentes

### 1. Animações / UI no dispositivo
- [x] Mascote com respiração (bob) e pulso de olhos no dashboard ao vivo
- [x] Layout LCD moderno macabro: tokens de tema + `uiCard`/`uiHeaderBar` únicos, menu com chip de ícone e footer com progresso, dashboard em cards, barras de sinal no seletor de alvo (redraw parcial mantido)
- [ ] Transição suave de seleção nos menus (destaque deslizando, sem flicker)
- [ ] Indicador animado de "trabalhando" nas telas de scan/captura (spinner/barra)
- [ ] Micro-animações por evento: captura, handshake, cliente novo (já há mood; falta timing fino)
- [ ] Modo econômico: reduzir redraw quando nada muda (bateria)

### 2. Funcionalidades ofensivas (lab autorizado)
- [ ] Karma com probe-responses (roadmap atual)
- [ ] PMKID com QR na tela (roadmap atual)
- [ ] Explorer GATT BLE pela web (roadmap atual)
- [ ] CSI motion detector / presença (roadmap atual)
- [ ] Wardriving com GPS (roadmap atual)
- [ ] Sessões de lab nomeadas: salvar alvo/canal/notas por sessão e exportar relatório
- [ ] Checklist de escopo na tela antes de iniciar ferramenta ativa (confirmação de autorização)

### 3. Organização do código
- [ ] Quebrar o `.ino` monolítico em módulos por domínio (portal, duck, ble, recon, ui, storage)
      mantendo o build Arduino — um módulo por vez, sempre compilando no CI
- [ ] Tabela única de ferramentas do Recon (nome/descrição/estado) para LCD + web não divergirem
- [ ] Constantes de layout/cores centralizadas (tema) em um header só
- [ ] Testes de host para lógica pura (parser DuckyScript, formatação, ring buffer)

### 4. Dashboard web mais completo
Revisão de 2026-12-09 (pedido do Raphael junto da trilha sonora): o
dashboard já tinha 4 abas, tiles de bateria/uptime/heap/flash, filtro de
capturas, cards de portal/Duck/BLE/Network/System/Skull Session e cards
acionáveis de recon/IR/BLE. Fechado nesta entrega: estado + liga/desliga
da trilha ambiente no card System (`POST /api/ambient` autenticado,
`ambient_on`/`ambient_playing` em `/api/status`), saúde ampliada (heap
livre/mínimo e PSRAM livre/total no card e na API) e filtro de capturas
com contagem "x de y", estado vazio e termo salvo na sessão do navegador.
- [x] Gráfico de atividade na aba Overview: buckets por minuto dos últimos
      15 min a partir do ring de eventos (barras no card Event Timeline)
- [x] Linha do tempo de eventos (boot, cliente entrou, captura, handshake,
      IR learn/replay, ambiente, purge) com exportação JSON/CSV
      (`/api/events.json`, `/api/events.csv`) — entrega de 2026-12-09:
      ring de sessão em RAM (64 eventos, timestamps de uptime, sem relógio
      de parede inventado); é a base para as sessões de lab da seção 7
- [x] Saúde do dispositivo: bateria, uptime, heap livre/mínimo, PSRAM e
      flash (tiles + card System + `/api/status`); temperatura fica de fora
      até haver leitura confiável no StickS3
- [x] Busca/filtro de capturas com contagem, vazio explícito e termo salvo
      na sessão; [x] paginação da tabela — entrega de 2026-12-10: pager
      Prev/Next + "Page X of Y" e seletor por página (10/25/50/All, salvo
      na sessão) sobre as linhas já renderizadas; o filtro recalcula as
      páginas e volta para a página 1, botões desabilitam nas pontas.
      Teto continua 50 em RAM (histórico completo no flash via CSV/JSON)
- **O que ainda falta, em prioridade:** 1) aba Recon completa (survey
  Wi-Fi e gráfico de canais entregues em 2026-12-10; faltam enumeração por
  host e hosts clicáveis — seção 6.4); 2) sessões
  de lab e radio manager com estado/progresso/cancelar por ferramenta
  (seção 7, agora apoiadas no ring de eventos); 3) temperatura se houver
  API confiável; 4) modo silêncio do túmulo e frases por evento editáveis
  (seção 9) — `prefers-reduced-motion` web entregue em 2026-12-10 nos dois
  blocos CSS do dashboard (animações/transições desligadas quando o sistema
  pede movimento reduzido; a página de settings já tinha a regra).
  (Paginação de capturas entregue em 2026-12-10.)
  (Timeline de eventos + gráfico de atividade entregues em 2026-12-09.)

### 5. README / imagens
- [x] Mapa visual dos menus (`media/menu_map.svg`) linkado no README
- [ ] GIF/SVG animado do boot e do mascote
- [ ] Foto real do dispositivo rodando (quando houver foto do hardware)
- [ ] Seção "arquitetura do código" apontando para os módulos após a quebra do monolito

### 6. Wi-Fi, recon interno e enumeração (aprofundamento)
Objetivo: survey Wi-Fi, recon da rede conectada e enumeração de serviços completos
para o tamanho do aparelho, organizados em módulos e fáceis de operar pelo
dashboard `/admin` (aba Recon acionável, não só cartões de estado). Já existe:
scan de APs (SSID/BSSID/canal/RSSI/cripto), ARP sweep com fabricante (OUI),
port scan TCP de portas comuns, SSDP/UPnP, probe/station sniffer, monitor de
pacotes, detector de deauth e DNS logger — mas port scan e SSDP ainda pouco
integrados à interface web.

**6.1 Survey Wi-Fi detalhado**
- [ ] Por AP: autenticação/cifra, RSSI atual/mín/máx, primeira/última vez visto,
      histórico curto de RSSI; largura de canal quando o driver expuser
- [x] Congestionamento por canal (1–13) com gráfico no dashboard e sugestão do
      canal menos ocupado — entrega de 2026-12-10: card "Wi-Fi Survey" na aba
      Recon + `GET /api/survey` (autenticado) sobre o último scan do LCD;
      score heurístico de sobreposição 2,4 GHz (potência linear por AP,
      vizinhos até ±4 canais com peso `1-|d|/5`, normalizado 0–100), canal
      mais silencioso destacado em osso, `best`/`age_s` na API e tabela de APs
      (SSID/BSSID/canal/RSSI/enc). Falta: APs com mesmo SSID agrupados;
      [ ] agrupamento mesmo-SSID/BSSID diferente segue na fila
- [ ] Clientes por AP (estações associadas, RSSI, tempo de observação) e SSIDs
      procurados em probe requests agregados por cliente
- [ ] Alertas: cliente novo, AP gêmeo (mesmo SSID, BSSID novo), salto de RSSI/canal

**6.2 Recon interno da rede conectada**
- [x] Aba Recon acionável no dashboard: scan ARP com tabela IP/MAC/fabricante
      e exportação CSV/JSON do inventário (reusa `/api/netscan`)
- [x] Contexto da rede no `/api/netscan`: SSID do uplink, IP próprio, gateway,
      máscara e DNS (`ctx`), mostrados acima da tabela no card Internal recon
      e incluídos na exportação JSON — entrega de 2026-12-09
- [ ] Hosts novos/sumidos entre varreduras (diff com timestamp)
- [ ] Nomes por reverse DNS/mDNS e SSDP/UPnP consolidados por IP/MAC
- [ ] Varredura segmentada para redes maiores que /24 (com progresso e cancelamento)

**6.3 Enumeração de serviços**
- [ ] Port scan configurável no dashboard (rápido/comum/personalizado, timeout,
      concorrência limitada), por host clicável na tabela de recon
- [ ] Banner grabbing leve: HTTP (título/Server), SSH, FTP, SMTP, Telnet, MQTT —
      só leitura do banner, sem exploração
- [ ] Fingerprint conservador (portas + banners + OUI + SSDP/mDNS), sempre
      rotulado como inferência, nunca como certeza
- [ ] Exportação JSON/CSV do inventário + enumerações por sessão de lab

**6.4 Dashboard**
- [ ] Aba Recon completa: survey Wi-Fi e gráfico de canais entregues
      (2026-12-10, card Wi-Fi Survey + `/api/survey`); faltam hosts clicáveis,
      enumeração por host, SSDP/mDNS e resultados consolidados
- [ ] Estados claros (executando/progresso/erro/último resultado) sem travar a UI;
      estruturas de resultado compartilhadas entre LCD e web

**6.5 Organização**
- [ ] Extrair módulos `wifi_survey`, `net_recon`, `service_enum` e
      `dashboard_recon` do monolito, um por vez, CI verde a cada etapa

**Limites honestos do ESP32-S3**
- Só 2,4 GHz e um rádio: scan/captura interrompe temporariamente AP/STA e não
  observa todos os canais ao mesmo tempo (channel hopping tem janelas cegas).
- MAC randomization dos clientes reduz correlação entre observações.
- ARP não atravessa roteador/VLAN; /24 é o tamanho prático de uma varredura.
- TCP connect scan é visível e lento em host filtrado; não é um Nmap completo.
  UDP é pouco confiável no dispositivo. Memória/flash limitam históricos longos.

### 7. Leva ofensiva orientada ao hardware (M5StickS3)
Pesquisa de referência (conceitos, sem copiar código): Bruce, ESP32 Marauder,
Evil-M5Project e GhostESP mostram o padrão esperado — módulos por rádio,
resultados persistentes, exportação e operação web. O diferencial do VEXZORD
deve ser organização, dashboard e uso dos periféricos próprios do StickS3.

**Capacidades reais a explorar**
- ESP32-S3 dual-core 240 MHz, 8 MB flash + 8 MB PSRAM: buffers maiores,
  histórico de survey, PCAP curto em RAM/LittleFS e UI web rica.
- Wi-Fi 2,4 GHz b/g/n + BLE 5: scan, promíscuo, AP/STA, ESP-NOW e BLE
  scan/advertising/GATT. Sem 5 GHz, sem Bluetooth clássico e com um único
  rádio 2,4 GHz compartilhado — Wi-Fi e BLE competem por airtime.
- USB-C nativo (CDC/JTAG e HID): Duck USB, console/PCAP por USB e payloads
  com confirmação física.
- IR TX/RX (RX via RMT): aprender, catalogar e reproduzir códigos em lab.
- Mic + speaker ES8311: alertas sonoros, detecção simples de nível/ruído e
  feedback de eventos; gravação só com indicação visível e consentimento.
- IMU BMI270: wake por movimento, orientação, tamper/movimento do aparelho e
  gestos simples de navegação.
- Display 135×240, botões, bateria de 250 mAh e expansão Grove/Hat2: GPS,
  CC1101, NFC ou outros rádios só como módulos externos detectados — nunca
  anunciar Sub-GHz/NFC/GPS como onboard.

**Prioridade organizada**
- [x] **Ops Center no dashboard:** cartão da leva ofensiva na aba Recon,
      deixando capacidades, limites e próximos módulos visíveis ao operador
- [ ] **Sessão de lab:** nome, escopo autorizado, alvo, canal, início/fim,
      notas, eventos e exportação JSON/CSV/PCAP por sessão
- [ ] **Radio manager:** fila única de jobs Wi-Fi/BLE com estado, progresso,
      cancelamento e intertravamento para não derrubar AP/dashboard sem aviso
- [ ] **Wi-Fi survey avançado:** timeline RSSI, congestionamento por canal,
      AP gêmeo/rogue, clientes/probes agregados e alertas de mudança
- [ ] **Captura de qualidade:** PMKID/handshake com indicador de completude,
      exportação para análise offline e QR/resumo na tela
- [ ] **LAN enum:** inventário com diff, mDNS/SSDP, portas configuráveis,
      banners HTTP/SSH/FTP/SMTP/Telnet/MQTT e fingerprint como inferência
- [x] **BLE lab (BLE Crypt):** timeline de advertisers e detecção heurística
      de trackers entregues (seção 11); explorer GATT e clone controlado
      seguem na fila
- [x] **IR lab:** aprender pelo RX, biblioteca nomeada, replay pelo TX e
      exportação de códigos pelo dashboard (importação fica para depois)
- [ ] **USB/HID lab:** biblioteca de payloads, prévia, confirmação física,
      registro de execução e parada imediata
- [ ] **Sensores:** IMU para wake/tamper, áudio para alertas e CSI para
      presença/movimento em ambiente controlado
- [ ] **Expansões:** capability flags para GPS/CC1101/NFC via Grove/Hat2,
      com UI só aparecendo quando o módulo for detectado

**Dashboard (requisito central)**
- Toda ferramenta nova nasce com: estado, progresso, último resultado,
  erro legível, cancelar, exportar e link para a sessão de lab.
- Aba Recon vira Ops: Wi-Fi, LAN, BLE, IR/USB e Sessões, sem esconder
  resultados só no LCD.
- Ações ativas exigem escopo autorizado visível e confirmação; resultados
  passivos ficam separados de ações que transmitem.

### 8. Personalidade viva (inspirado no Pwnagotchi, implementação própria)
Referência estudada: [jayofelony/pwnagotchi](https://github.com/jayofelony/pwnagotchi)
(fork atual do projeto do evilsocket, GPL3). É um Raspberry Pi rodando
bettercap que vive do ambiente Wi-Fi ao redor: captura material WPA
(handshakes/PMKID em PCAPNG), tem personalidade com humores/expressões/frases
na tela, mede o tempo em épocas (epochs), expõe web UI e plugins, e unidades
próximas se anunciam por um protocolo próprio sobre 802.11. A versão atual
removeu a IA (A2C) por instabilidade do firmware Wi-Fi e bateria — lição
direta para nós: **personalidade e observação sim, "aprendizado" pesado não**.
Nada de código/assets copiados; só as ideias abaixo, reimplementadas para o
M5StickS3, com a caveira como mascote e o dashboard `/admin` como centro.

**O que aproveitar**
- [x] **Humor por atividade + sessão/épocas no dashboard:** card "Skull
      Session" na Overview com época atual (janelas de 5 min de uptime),
      progresso da época, humor derivado da atividade observada
      (clientes/BLE/hosts/estações/Pwnagotchis vistos), frase da caveira e
      contadores da sessão; mesmos dados em `/api/status`
      (`epoch`, `epoch_pct`, `activity`, `skull_mood`). O humor do mascote
      no LCD também passa a farejar quando há atividade, não só cliente AP.
- [ ] **Frases por contexto:** repertório pt-BR por humor/evento (cliente
      novo, captura, handshake, ambiente vazio, bateria baixa), sem repetir
      a mesma frase em sequência; frases editáveis pelo dashboard.
      (Parcial: frases por humor no dashboard e do mascote no LCD já
      rotacionam sem repetir em sequência; faltam frases por evento e
      edição pelo dashboard.)
- [ ] **Memória de ambiente (observação, não IA):** resumo por canal/AP
      visto (RSSI médio, última vez, clientes) persistido em LittleFS/NVS
      com teto de tamanho, para a caveira "lembrar" onde já esteve e o
      survey sugerir canal/tempo de permanência — heurística simples e
      explicável, nada de rede neural no ESP32-S3.
- [x] **Estatísticas de vida:** sessões (boots), épocas completadas,
      almas da sessão vs. lifetime, recorde de atividade e tempo caçando
      vs. entediada, persistidos em NVS (escrita no máximo 1×/min) e
      mostrados no card Skull Session, em `/api/status` e exportáveis em
      `/api/skull-life.json`. (Gráfico simples e handshakes por sessão
      ficam para uma próxima entrega.)
- [ ] **Módulos no lugar de plugins:** registro interno de ferramentas
      (nome, rádio, estado, último resultado) alimentando LCD + dashboard
      da mesma tabela — sem carregar código externo em runtime.
- [ ] **Encontro com outras unidades:** aproveitar o detector de
      Pwnagotchi já existente e, depois, anúncio próprio VEXZORD↔VEXZORD
      (ESP-NOW ou IE customizado) com nome/humor/época no dashboard —
      só em lab, sem interferir no rádio principal.
- [ ] **Modos de operação nomeados:** MANU (USB/config), AUTO (observação
      passiva) e LAB (ferramentas ativas com escopo autorizado), visíveis
      no LCD e no dashboard, com troca segura pelo radio manager.

**O que NÃO cabe no ESP32-S3**
- bettercap/Linux, PCAPNG longo e cracking: captura é curta e a análise é
  offline no PC; o aparelho coleta e exporta, não quebra senha.
- IA/RL (A2C/LSTM) e plugins Python: CPU/RAM/bateria não comportam; o
  substituto é heurística leve + estatísticas persistidas.
- Monitor mode contínuo multicanal como num Pi com adaptador dedicado:
  um rádio 2,4 GHz só, compartilhado com AP/dashboard/BLE — observação
  sempre em janelas, com channel hopping e pausas para a web UI.
- E-ink de baixo consumo: nosso LCD consome mais; humor/animação precisam
  de redraw econômico e brilho adaptativo para a bateria de 250 mAh.

### 9. Identidade macabra (a proposta do projeto)
O VEXZORD é um projeto de tema **macabro**: caveira mascote viva, risada
maligna, sangue, almas e cemitério — em tudo, do boot ao dashboard. Não é
enfeite solto: é a identidade que amarra LCD, web e README. Toda entrega
nova deve soar/ parecer VEXZORD sem esconder o estado real da ferramenta.

**Visual**
- Paleta única: osso (`C_BONE*` / `--bone`), sangue fresco e seco
  (`C_BLOOD*`, `C_HDR_*` / `--blood`, `--eye`), cinza de cinzas para texto
  secundário (`C_MUTED` / `--mut`) e fundo quase-preto quente. Verde só
  como sinal funcional de "ativo/ok", nunca como cor de marca.
- A caveira do código é O mascote: olhos vermelhos que olham para os
  lados devagar, piscam, respiram (bob) e abrem a mandíbula rindo. Nada
  de mascote novo nem emoji genérico substituindo ela no LCD; no web, o
  💀 do topo é o avatar dela e reage (heartbeat/glitch/gotas de sangue).
- Sangue com parcimônia: gotas nas margens/header, poça no rodapé,
  respingo em captura. Nunca cobrir menu, número ou botão; legibilidade
  e contraste vêm antes do efeito. Redraw econômico por causa da bateria.

**Sons**
- A risada maligna sintetizada (7 sílabas "ha" descendentes) é a
  assinatura sonora. Momentos certos: boot, captura nova e handshake —
  nunca em navegação, scan passivo ou repetição em rajada.
- Anti-spam: cooldown mínimo entre risadas de captura (a mandíbula só
  anima quando o som realmente toca); toggle e volume sempre respeitados
  (`laughOn`/`soundOn`/`spkVol`). No navegador, sem autoplay: risada web
  só por clique na caveira.
- Sons funcionais (beep de navegação/alerta) continuam curtos e secos,
  para a risada seguir sendo o evento especial.
- [x] **Trilha sonora macabra de fundo (2026-12-09):** loop original
  esparso em ré menor (drones graves de órgão + sino distante, silêncios
  longos) em canal dedicado e volume baixo, agendado por `millis()` sem
  `delay()`. Toggle persistente `ambientOn` (NVS, ligado por padrão),
  desligável no LCD (Configuration > Ambient), em `/settings` e no
  dashboard (card System). Respeita `soundOn`/`spkVol`, pausa para a
  risada, IR Learn (amp desligado) e Duck executando, e retoma sem
  rajada de notas atrasadas. Sem teste em hardware nesta entrega.
- [x] **Navegação com clique ósseo + órgão macabro no boot:** mover =
  clique de osso curto, confirmar = dois passos graves de órgão
  (D3→A2), voltar = gemido descendente (A2→E2); tudo enfileirado em
  canais dedicados sem `delay()` (não atrasa a navegação), com
  anti-spam de 70 ms, silêncio durante a risada e toggle/volume
  respeitados. No boot, melodia própria em ré menor sincronizada:
  drone grave nos olhos, uma nota por letra do título, linha
  descendente no sangue escorrendo e então a caveira rindo com a
  mandíbula — sem alongar o boot (o boot atual não tem pulo por tecla).

**Frases**
- A caveira fala pt-BR curto e sombrio, por humor/evento: faminta
  ("o cemiterio esta quieto..."), farejando ("sinto cheiro de almas no
  ar"), animada ("a cacada esta rendendo..."), eufórica ("MUAHAHA! que
  banquete sombrio!"). No LCD, frases ≤14 caracteres para caber no card.
- Rótulos do dashboard seguem o padrão atual em inglês (Souls, Hunting,
  Dormant, Purge...), com a frase da caveira em pt-BR como "presságio"
  no topo e no card Skull Session. Nomes técnicos (SSID, MAC, epoch)
  não são renomeados a ponto de confundir a operação.
- Sem repetir a mesma frase em sequência e sem frase que prometa o que a
  ferramenta não fez (humor deriva de contadores reais observados).

**Dashboard `/admin`**
- Mesma identidade do LCD: topo com caveira + glitch + gotas, cards
  osso/sangue, abas Overview/Souls/Duck/Recon e o card Skull Session
  mostrando humor, frase, época da vigília, fome/atividade e se a risada
  está armada. Toda ferramenta nova nasce nesse tema, com estado,
  progresso, erro e exportação — macabro, mas operável.
- [x] **Primeira harmonização:** frases de humor mais sombrias (dashboard
  + LCD), presságio da caveira no topo do `/admin`, linha "Evil laugh"
  no Skull Session e cooldown anti-spam na risada de captura.
- [ ] Frases por evento (cliente novo, handshake, bateria baixa) sem
  repetição, editáveis pelo dashboard.
- [x] `prefers-reduced-motion` no web (2026-12-10): regra
  `@media (prefers-reduced-motion:reduce)` nos dois blocos CSS do
  dashboard (`/admin` e página legada) desligando animações e transições;
  a página de settings já tinha regra própria. Falta só o modo
  "silêncio do túmulo" (sem animação/som) para uso discreto em lab.

## Regras de execução
1. Uma entrega pequena e verificável por vez; CI verde antes de considerar pronto.
2. Sem hardware para testar: mudança de UI delimitada + revisão estática; validar no aparelho depois.
3. Nada de copiar código de outros projetos sem licença/crédito — inspiração de conceito, implementação própria.

### 10. IR Lab — aprender, salvar, reproduzir (entregue)
Pesquisa: a doc oficial do StickS3 fixa IR TX em GPIO46 e RX em GPIO42,
recepção obrigatoriamente pelo periférico RMT (GPIO não funciona) e exige o
amplificador do speaker desligado durante a recepção; distância mínima
recomendada de 30 cm entre controle e receptor. Projetos de controle
universal em ESP32 (IRremoteESP8266 e afins) mostram o padrão: capturar
timings brutos como fallback universal, decodificar protocolos conhecidos
só para nomear, biblioteca persistente e replay pela web. Implementação
própria, sem biblioteca nova — direto no driver RMT do ESP-IDF.

- [x] **Aprender:** Recon > IR Lab > Learn Signal desliga o speaker, arma o
      RMT RX (1 µs/tick, gap de 20 ms fecha o frame), ignora repeat NEC,
      achata os símbolos active-low em mark/space e salva em LittleFS
      (`/ir/slotN.ir`, até 8 slots, 512 timings). NEC é reconhecido só para
      nomear (`NEC Axxxx Cxx`); o resto vira `RAW n pulses`.
- [x] **Reproduzir:** RMT TX com portadora de 38 kHz / duty 33%, mark =
      portadora ligada; picker no LCD (Replay/Delete) e replay pelo
      dashboard. Canal RMT é criado e destruído a cada uso.
- [x] **Dashboard:** tile IR Lab + card "IR Crypt" na aba Recon com
      replay/delete por slot, exportação JSON (`/api/ir/export.json`),
      lista (`/api/ir/list`) e `ir_saved` em `/api/status` — tudo atrás da
      mesma autenticação do `/admin`.
- [ ] Importação de códigos pelo dashboard, renomear slots, portadora
      configurável (36/38/40 kHz) e presets de TV/AC.
- Limites honestos: sem hardware nesta entrega — pinos/timings conferidos
      na documentação oficial e lógica validada fora do aparelho; alcance
      real, polaridade no LED e captura de controles de AC (frames longos)
      precisam de teste no StickS3. Frame é um snapshot: replay repete
      exatamente o que foi aprendido, sem repeat automático ao segurar.

### 11. BLE Lab — BLE Crypt entregue, GATT explorer depois
Referências externas estudadas só como conceito (implementação própria, sem
copiar código): **Bruce** (módulos por rádio, BadBLE/HID, WebUI), **ESP32
Marauder** (filtros, detecção de trackers/skimmers, exportação), **GhostESP**
(classificação de advertisers, RSSI tracking), **Evil-M5Project** (Wall of
AirTags/Flipper, GATT explorer, foco M5Stack) e **Flipper Zero** (UX por
aplicativo; stock é peripheral/broadcaster, não referência de GATT client).
O que não cabe no StickS3: Bluetooth clássico/BR-EDR/SPP, sniffer promíscuo
de conexões de terceiros, quebra de pareamento, Sub-GHz/NFC/GPS onboard e
BLE intenso simultâneo ao AP/dashboard (rádio 2,4 GHz compartilhado).

- [x] **BLE Crypt (timeline + classificação):** cada advertiser guarda
      primeira/última vez visto, contagem de anúncios, RSSI
      atual/mín/máx/média, company id, tipo do fabricante, service UUIDs,
      appearance, TX power e connectable. Classificação heurística:
      Apple Find My (`0x004C`+`0x12`), iBeacon (`0x004C`+`0x02`), Google
      Find My (`0xFEAA` frame `0x40/0x41`), Eddystone (`0xFEAA`), Fast Pair
      (`0xFE2C`), Samsung SmartTag (`0xFD5A`), Tile
      (`0xFEED/0xFEEC/0xFD84`), Chipolo (`0xFE33`), DULT (`0xFCB2`),
      Flipper e skimmer suspeito por nome — sempre rotulado como
      heurística (MAC rotaciona, payload pode ser falsificado).
- [x] **LCD:** tela BLE CRYPT com tipo sob o nome (vermelho para tracker),
      contagem de anúncios e total de trackers no cabeçalho.
- [x] **Dashboard:** card "BLE Crypt" na aba Recon com tabela, filtro por
      tipo e exportação CSV/JSON; endpoints autenticados `/api/ble/list` e
      `/api/ble/export.json`, mais `ble_trackers`/`ble_last_scan_age` em
      `/api/status`. Os dados vêm do último BLE Scan rodado no LCD (o scan
      continua sendo trabalho do aparelho, pelo rádio compartilhado).
- [ ] **Explorer GATT somente leitura pelo dashboard:** reaproveitar o dump
      do Clone (serviços/características/propriedades/valores legíveis);
      escrita em características só em entrega separada, com confirmação e
      escopo de lab.
- Limites honestos: sem hardware nesta entrega — API conferida no guia de
  migração BLE do arduino-esp32 4.0, JS validado com `node --check` e
  classificação testada fora do aparelho; compilação fica para o CI e a
  validação real (assinaturas no ar, TX power/appearance quando presentes)
  para o StickS3.
