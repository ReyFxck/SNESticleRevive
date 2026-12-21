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
- PCSX2 2.8.2 (AppImage extraída / AppRun ou binário equivalente),
  com suporte a `-datapath` e `-logfile`.
- BIOS PS2 de 4 MiB fornecida pelo usuário e os três ELFs da mesma
  revisão: `SNESticle.elf`, `SNESticle-diag1.elf`, `SNESticle-diag2.elf`.
  Não colocar BIOS, cartões, saves, ROMs, logs privados ou capturas no Git.

## Executar

Em um sistema Linux comum, dentro de uma sessão Xvfb exclusiva:

```sh
xvfb-run -a --server-args="-screen 0 800x600x24" \
  env SNES_ISOLATED_DISPLAY=1 QT_QPA_PLATFORM=xcb LIBGL_ALWAYS_SOFTWARE=1 \
  python3 tools/pcsx2_lab.py \
  --pcsx2 /caminho/pcsx2/AppRun --ps2-bios /dados/ps2-bios.bin \
  --builds /builds/snesticle --out /tmp/snesticle-lab
```

O preset `tools/pcsx2-lab/PCSX2.ini` é copiado para o datapath exclusivo
de cada variante. A BIOS, a ROM e os memory cards de teste são temporários.
O resultado guarda somente logs e JSON (e uma captura virtual opcional
via `--capture`). Use um novo diretório de saída para cada execução;
não reutiliza estados ou configurações pessoais.

Para workers isolados sem sockets X11 Unix, foi reaproveitado o wrapper
autenticado do laboratório NooDS. Não o execute em máquina comum:

```sh
SNES_ISOLATED_DISPLAY=1 SNES_X_DISPLAY=122 XVFB_BIN=/caminho/Xvfb \
  tools/pcsx2-lab/run-isolated-display.sh \
  python3 tools/pcsx2_lab.py --pcsx2 /caminho/pcsx2/AppRun \
  --ps2-bios /dados/ps2-bios.bin --builds /builds/snesticle \
  --out /tmp/snesticle-lab
```

O runner verifica três observações alternadas de cor (verde/azul) da ROM homebrew
gerada em `make_audio_rom.py`. O 65816 envia o programa ao SPC700 pelo IPL
e só começa o heartbeat depois da confirmação de que os registradores
S-DSP foram configurados: oito vozes, BRR com preditor e loop, echo e
oito coeficientes FIR não nulos. A fixture não contém conteúdo de jogos.

Para Diag1/Diag2, exige adicionalmente identidade CRC da ROM e ao menos
duas janelas completas de frames/core e áudio. O JSON inclui tempos de
CP0 Count, capacidade estimada pelo profiler, cadência, SPC/mixer,
underruns, silêncio, tamanho de fila, RPC e rebuffer. Os logs são
mantidos para diagnóstico de falhas. Release exige somente o heartbeat,
pois não possui os contadores de áudio/frame dos Diags.

Ajuste duração, variante ou carga: `--variants diag1 --seconds 30`.
Para ROMs SNES legítimas já fornecidas pelo usuário, use
`--rom /dados/meu-jogo.sfc --capture`. Nesse caso o runner grava a
execução como **observação**, não aprovação de correção: uma ROM comum
não possui o heartbeat da fixture. A captura e a contagem de amostras
de tela distintas auxiliam a investigação de tela preta; os Diags podem
confirmar progresso de frames. Não há verificação de áudio audível.

Para A/B rode os mesmos comandos com ELFs de duas revisões, em sequência,
sob o mesmo preset, ROM e duração; compare a mediana de `core[].core_ms`
após a primeira janela, e contadores de áudio nas mesmas janelas.
Repita a série antes de concluir sobre variações pequenas.

```sh
python3 tools/pcsx2-lab/test_lab.py
```

Esse teste host, também executado na CI, valida o cabeçalho/checksum,
tabela SPC700/BRR, reconhecimento das cores e parser. A CI pública não
usa BIOS nem executa PCSX2: a execução nativa é feita no lab privado.

## Primeira medição — 2026-12-15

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
tempo do host, não em frames SNES: para reprodução frame a frame,
use o movie de controles do ROM Lab portátil.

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
python3 tools/pcsx2-lab/compare.py /dados/base/summary.json \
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
runner aceita um checkpoint SNRSTATE v1 do slot 1 e um modelo local de
memory card em pasta do PCSX2 (criado pelo próprio SNESticle ao salvar
no slot 1, usando o nome do ROM do lab `000-workload.sfc` ou `.smc`).
O runner copia esse cartão para o diretório temporário, preserva o nome
PS2 original na metadata do arquivo e corrige o tamanho gravado.

```sh
# Acrescentar às opções normais, com caminhos exclusivamente privados:
--rom /dados/rom.sfc --checkpoint /dados/cena.state \
--card-template /dados/cartao-modelo --variants diag1 --seconds 24 \
--capture-periodic --snapshot-every 3
```

Por padrão, L2/Cross dispara a carga do slot 1 após dois segundos;
`--events 2:l:0.5 ...` permite acrescentar movimentos do personagem.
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
python3 tools/pcsx2-lab/compare_gsu_windows.py \
    /dados/base/diag1/emulog.txt /dados/candidato/diag1/emulog.txt \
    --skip 1 --limit 8
```

O resultado exige o mesmo frame salvo, janelas consecutivas, contagens
de instruções GSU, CPU/SPC e direção iguais. `--skip` e `--limit`
selecionam janelas completas comuns, e não mudam a execução. A janela
pré-load nunca é incluída. Logs sem marcador de load e source-end são
rejeitados; não se deve apresentar a abertura como gameplay. Use ROM
sem cabeçalho de copier quando comparar a identidade de um savestate.

### Private SPU2 waveform capture

For a separate signal-quality replay add `--capture-pcm` to the same lab
command. This selects SDL's disk audio driver instead of Null and keeps
the host SDL output in `spu2.raw` inside the private result directory.
Set PCSX2 `SyncMode = Disabled` explicitly; the former value `None` was
not recognized by the 2.8.2 parser and could silently fall back to its
default time-stretch. The capture uses a 150 ms host-side buffer instead
of the 50 ms default to reduce host callback starvation. Even with sync
disabled, host buffering and timing can introduce discontinuities; this
capture is not a direct DSP trace. The JSON records these capture settings.
The PCSX2 2.8.2 AppImage used in the lab logged F32LE, two channels at
48 kHz; verify the actual SDL format in `stdout.txt` before analyzing
other builds. No speaker output or graphics window is required.

Do not upload the raw capture, ROM, BIOS, memory card or save state.
A PCM capture is not a timing benchmark, because the output backend is
different. Keep a separate Null-output replay for guest-cycle comparisons.
A flat queue underrun counter does not rule out phase cancellation,
discontinuous PCM, duplicated/omitted packets or other signal distortion.
