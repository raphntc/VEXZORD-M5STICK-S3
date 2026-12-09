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
- [ ] Gráfico de atividade (clientes/capturas ao longo do tempo) na aba Overview
- [ ] Linha do tempo de eventos (cliente entrou, captura, handshake) com exportação
- [ ] Saúde do dispositivo: heap livre, temperatura, bateria, flash (parte já existe)
- [ ] Busca/filtro salvo e paginação na tabela de capturas

### 5. README / imagens
- [x] Mapa visual dos menus (`media/menu_map.svg`) linkado no README
- [ ] GIF/SVG animado do boot e do mascote
- [ ] Foto real do dispositivo rodando (quando houver foto do hardware)
- [ ] Seção "arquitetura do código" apontando para os módulos após a quebra do monolito

## Regras de execução
1. Uma entrega pequena e verificável por vez; CI verde antes de considerar pronto.
2. Sem hardware para testar: mudança de UI delimitada + revisão estática; validar no aparelho depois.
3. Nada de copiar código de outros projetos sem licença/crédito — inspiração de conceito, implementação própria.
