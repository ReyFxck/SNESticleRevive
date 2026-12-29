# SNESticle PS2 — laboratório nativo em PCSX2, sem monitor

O laboratório executa o ELF normal de Release, Diag1 ou Diag2, não uma
variante especial da emulação SNES. Abre uma instância isolada de PCSX2,
navega pelo browser real via controle virtual, carrega uma ROM por HostFS
e observa o progresso. A configuração é fixa: sem cycle skip, overclock,
speedhacks adicionais, patches ou Instant VU1. O GS é software em Xvfb
(sem janela no desktop do usuário); SPU2 tem saída Null, mas o dispositivo
emulado, o mixer e RF-AUDS2 continuam trabalhando. Não é uma medição no
hardware físico nem um teste auditivo.

## Requisitos

- Linux, Python 3, Xvfb, xauth, xwininfo, xdpyinfo, ImageMagick `import`,
  bibliotecas libX11 e libXtst, Mesa llvmpipe.
- PCSX2 2.8.2 ou 2.9.269 (AppImage extraída / AppRun ou binário equivalente),
  com suporte a `-datapath` e `-logfile`.
- BIOS PS2 de 4 MiB fornecida pelo usuário e os três ELFs da mesma
  revisão: `SNESticle.elf`, `SNESticle-diag1.elf`, `SNESticle-diag2.elf`.
  Não colocar BIOS, cartões, saves, ROMs, logs privados ou capturas no Git.

## Executar

Em um sistema Linux comum, dentro de uma sessão Xvfb exclusiva:

```sh
xvfb-run -a --server-args="-screen 0 800x600x24" \
  env SNES_ISOLATED_DISPLAY=1 QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1 \
  python3 .github/lab/pcsx2_lab.py \
  --pcsx2 /caminho/pcsx2/AppRun --ps2-bios /dados/ps2-bios.bin \
  --builds /builds/snesticle --rom /dados/meu-jogo.sfc --out /tmp/snesticle-lab
```

O preset `.github/lab/pcsx2-lab/PCSX2.ini` é copiado para o datapath exclusivo
de cada variante. A BIOS, a ROM e os memory cards de teste são temporários.
O resultado guarda somente logs e JSON (e uma captura virtual opcional
via `--capture`). Use um novo diretório de saída para cada execução;
não reutiliza estados ou configurações pessoais.

Para workers isolados sem sockets X11 Unix, foi reaproveitado o wrapper
autenticado do laboratório NooDS. Não o execute em máquina comum:

```sh
SNES_ISOLATED_DISPLAY=1 SNES_X_DISPLAY=122 XVFB_BIN=/caminho/Xvfb \
  bash .github/lab/pcsx2-lab/run-isolated-display.sh \
  python3 .github/lab/pcsx2_lab.py --pcsx2 /caminho/pcsx2/AppRun \
  --ps2-bios /dados/ps2-bios.bin --builds /builds/snesticle \
  --rom /dados/meu-jogo.sfc --out /tmp/snesticle-lab
```

Em workers sem Xvfb, pode-se optar por `XORG_BIN=/usr/lib/xorg/Xorg`
com o driver dummy instalado, no lugar de `XVFB_BIN`. O wrapper cria um
display virtual autenticado, sem dispositivos físicos, e encerra o
servidor ao terminar. O worker deve ser isolado porque X11 TCP é ativado.
PCSX2 2.9.269 foi recuperado de um artefato oficial do
[PCSX2](https://github.com/PCSX2/pcsx2/actions) e executado nesse ambiente.
A partir da reorganização da main, o runner exige uma ROM local com `--rom`.
Não gera ROM de teste artificial. Para Diag1/Diag2, verifica a identidade CRC e registra frames/core e áudio; se houver janelas suficientes, indica progresso observado. Release permite observação de tela, sem contadores Diag. Progresso não prova precisão, compatibilidade ou FPS em hardware físico.

A CI pública compila e empacota os ELFs, sem ROMs/BIOS e sem PCSX2. O laboratório privado compara o mesmo jogo, cena, configuração e janelas de frames entre revisões. Não publique arquivos privados.

## Registro histórico — primeira medição de 2026-12-15 (fixture retirada)

PCSX2 2.8.2, GS software/llvmpipe, preset estrito, carga original gerada,
15 segundos de observação por variante, sem saves. Candidate
`5139581` (CI 49689607111), baseline `5f41df8` (CI 49687395978).
A captura nativa terminou com as seguintes verificações:

| Build | Heartbeat | Último checkpoint do core | Mediana core ms (f240–840) | Capacidade estimada | Underruns / silêncio |
|---|---:|---:|---:|---:|---:|
| Baseline Diag1 | PASS | 840 | 12.667 | 78.9 fps | 0 / 0 |
| Atual Release | PASS | sem contador | — | — | não medido |
| Atual Diag1 | PASS | 840 | 12.473 | 80.1 fps | 0 / 0 |
| Atual Diag2 | PASS | 840 | 12.671 | 78.9 fps | 0 / 0 |

A cadência observada no guest para os Diags foi ~59,94 FPS. O ganho no
tempo médio mediano do core de Diag1 foi ~1,53%; uma execução por revisão,
sem amostra de variabilidade. A capacidade estimada é diferente da
cadência de exibição e não deve ser apresentada como FPS real do PS2.
O mix foi reportado em 17% do core no baseline versus 16% no atual
(aproximações arredondadas do profiler). Não houve underruns, frames
silenciosos, backpressure ou missed refills nas janelas dos Diags.
O Release ficou ativo alternando as cores da fixture; não comprova que
Star Fox ou outras ROMs comerciais estejam corrigidas, nem que o áudio
esteja perfeito em um console real.

## Reproduzir uma cena com controle virtual

Para sair de uma abertura ou navegar até uma cena específica, o runner
aceita ações agendadas relativamente ao início da observação da ROM:

```sh
# Acrescentar ao comando do runner acima:
--rom /dados/meu-jogo.sfc --variants diag1 --seconds 36 \
--events 5:Return 11:Return 17:Return 21:k \
--snapshot-every 3 --capture-periodic --capture
```

Os nomes são as teclas do preset (Return = Start, k = Cross, l = Circle,
setas = direcional). Cada ação aceita duração opcional em segundos,
por exemplo `11:Return:0.2`. O JSON registra o instante agendado e o
instante observado das ações que foram executadas. Os eventos são em
tempo do host, não em frames SNES; para comparações, use checkpoints de cena privados e janelas equivalentes.

O JSON inclui hashes periódicos da amostra central da tela e a maior
duração observada sem mudança dessa amostra. Uma tela estática por si
só não indica travamento (por exemplo, tela de título ou menu).
Quando disponíveis, também inclui PC/estado do 65816 e SPC700 e as
portas entre ambos. A combinação de imagem, PC e portas é útil para
distinguir espera lógica de lentidão. As capturas são opcionais e
devem permanecer privadas.

Consulte [o diagnóstico da matriz de três jogos](PCSX2-GAME-DIAGNOSTICS-2026-12-15.md).

## Comparação A/B por janela e checkpoint

```sh
python3 .github/lab/pcsx2-lab/compare.py /dados/base/summary.json \
  /dados/candidate/summary.json --variant diag1 --first-frame 240
```

O comparador recusa ROM/variante/carga, cadência regional e roteiros de
input diferentes. Mostra medianas para janelas comuns e, separadamente,
para janelas cujos checkpoints amostrados de CPU/APU coincidem. Não
confundir essa igualdade amostrada com hash integral do estado, nem
cadência reportada no guest com FPS de um console físico. Input em tempo
do host continua sujeito a diferenças de cena; não usar janelas com
checkpoints divergentes para afirmar ganhos determinados. O relatório
agregado omite caminhos, hashes de ROM, registradores e capturas. Campos
sem medições ficam nulos, não zero. Os contadores de áudio são cumulativos
até a última janela comum; GS e skips são somados por janela. Os contadores
GS são emitidos antes de `snes-frame`, portanto pertencem ao próximo
checkpoint, não ao anterior.

For CPU-focused comparisons, the parser captures `[snes-perf-split]` and
calculates `cpu_ms` and `cpu_no_sync_ms` from actual average EE cycles. The
second excludes nested PPU synchronization, not other nested device work.
The comparator also sums the WRAM/VBlank folded iteration counts over the
same common windows, keeping an absent legacy metric distinct from zero.

## Checkpoints de cena (privados, dezembro de 2026)

Para comparar a mesma cena sem percorrer toda a abertura novamente, o
runner aceita um checkpoint SNRSTATE v1 do slot 1. Por padrão, o runner
configura o HostFS no diretório temporário do guest e deposita o checkpoint
no slot 1 de `000-workload` antes do boot. Não exige um memory card
preparado. Para ELFs antigos sem suporte ao HostFS, passe
`--card-template /dados/cartao-modelo` (cartão PCSX2 em pasta criado pelo
próprio SNESticle ao salvar o ROM de nome `000-workload.sfc` ou `.smc`).
Nesse modo, o runner copia o cartão e corrige o tamanho na metadata.

```sh
# Acrescentar às opções normais, com caminhos exclusivamente privados:
--rom /dados/rom.sfc --checkpoint /dados/cena.state \
--variants diag1 --seconds 24 \
--capture-periodic --snapshot-every 3
```

Por padrão, L2 + Circle dispara a carga do slot 1 seis segundos após
selecionar o ROM. O runner mantém os dois botões independentes no PCSX2
(`1` e `l`), enviando ambos juntos; L2 + Cross salva, não carrega.
`--events 6:1+l:0.5 ...` permite acrescentar movimentos do personagem.
Em máquinas lentas, ajuste o instante e confirme a mensagem de carga.
O CRC32 e tamanho do ROM precisam coincidir com o cabeçalho do state.
Cabeçalhos de copier de 512 bytes são desconsiderados na identidade; use
uma imagem linear caso a ROM precise de desentrelaçamento.
O cartão original não é modificado. O resultado guarda somente o hash
do checkpoint, não seu conteúdo. Confirme visualmente a cena carregada
e compare as janelas após a carga; a solicitação de quickload sozinha
não comprova que o state foi aceito. Não publique os checkpoints, o
cartão, ROMs, BIOS ou capturas de material privado.

### Comparação SuperFX após carregar checkpoint

Nos builds com diagnóstico, um carregamento SuperFX bem-sucedido inicia
uma janela nova com o frame de origem restaurado. Use o comparador
dedicado; ele não usa a posição numa sequência de timestamps de host:

```sh
python3 .github/lab/pcsx2-lab/compare_gsu_windows.py \
    /dados/base/diag1/emulog.txt /dados/candidato/diag1/emulog.txt \
    --skip 1 --limit 8
```

O resultado exige o mesmo frame salvo, janelas consecutivas, contagens
de instruções GSU, CPU/SPC e direção iguais. `--skip` e `--limit`
selecionam janelas completas comuns, e não mudam a execução. A janela
pré-load nunca é incluída. Logs sem marcador de load e source-end são
rejeitados; não se deve apresentar a abertura como gameplay. Use ROM
sem cabeçalho de copier quando comparar a identidade de um savestate.


### Perfil de cenas reais (2026-12-28)

PCSX2 2.9.271-3-g455d879a2, preset do laboratório (EE 100%, sem cycle skip,
speedhacks listados desativados, áudio Null). Builds Diag1 de `c11b3a1`
(base) e `9baafb2` (candidata), janelas de 120 frames. Nenhum arquivo
de jogo, save, BIOS, captura ou log privado acompanha este documento.

| Carga / janela | Core base (ms) | Core candidata (ms) | Cadência candidata (FPS) | Pico core candidata (ms) |
|---|---:|---:|---:|---:|
| Jurassic Park, slot 1 restaurado, f360 | 14.206 | 14.228 | 59.4 | 14.95 |
| Jurassic Park, movimento interno, f960 | 14.391 | 14.447 | 47.6 | 28.78 |
| Doom, GSU ativo, f960 | 82.118 | 82.178 | 11.1 | 93.51 |
| Star Fox, f600 (candidata apenas) | — | 24.08 | 35.1 | 35.79 |

A carga do checkpoint Jurassic Park foi confirmada visualmente pelo aviso
de slot carregado. Os inputs ocorreram em tempo de host; somente f360
coincidiu no checkpoint CPU/SPC amostrado entre f360 e f1080. As janelas
pesadas de Doom divergiram no checkpoint e na aposentadoria GSU, logo
não são prova de ganho/regressão percentual; são diagnóstico de carga.
Star Fox foi validado com cópia privada linear, sem cabeçalho de copier.
Diag2 fornece contadores adicionais, mas não deve ser comparado em
velocidade com Diag1. A cadência medida é a de apresentação do emulador,
não a taxa de animação original do jogo nem uma medição no console físico.

- Jurassic Park interior: Mode 7 (todas as linhas da janela f960); 29
  frames acima de 105% do orçamento, sync CPU/PPU ~5,12 ms e CPU sem sync
  ~6,19 ms por frame. Evitar somar percentuais inclusivos de CPU e PPU.
- Doom f960: 54,192 ms GSU + 27,986 ms restante do core; 19,309 milhões
  de instruções GSU e 1,244 milhões de sincronizações ativas no total
  da janela. Backend cached-block: 518.814 instruções (~2,69%); JIT
  desativado, kernel de plot sem hits. Priorizar redução de custo por
  entrada/slice e cobertura útil comprovada, sem afrouxar IRQ/eventos.
- Star Fox f600: 10,34 ms GSU + 13,74 ms restante do core; teste
  complementar de workloads menores.
- Meta: 16,67 ms máximo por frame a 60 Hz, com espaço adicional para o
  frontend; Doom precisa melhorar o GSU **e** o restante do núcleo.

O runner agora inclui `gsu_motion`, `gsu_windows` (totais nativos
convertidos em ms por frame), `gsu_sync`, `gsu_block`,
`gsu_kernels`, `gsu_jit`, `gsu_dispatch` e `ppu_modes` no JSON.
Os tempos permitem separar GSU/restante sem depender de porcentagens
arredondadas. O comparador recusa checkpoints de cena diferentes e
separa métricas GSU de janelas que também coincidem em source-end,
número de frames, aposentadoria e checkpoint CPU/APU amostrado; isso
não prova equivalência completa de estado. Dados ausentes ficam nulos.
Não há mudança de timing do guest, DSP4 ou frameskip neste lote.
