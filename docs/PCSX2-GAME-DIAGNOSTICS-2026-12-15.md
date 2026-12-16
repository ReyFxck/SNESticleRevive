# Matriz de observação de jogos — 2026-12-15

Revisão testada: `0e087173bdf60b306002348cf47ed3f9617106c2`
(builds nativos da CI 49691119344). PCSX2 2.8.2, GS software em Xvfb,
preset estrito sem cycle skip ou overclock, sem memory cards prévios.
As ROMs e BIOS fornecidas pelo usuário permanecem fora do Git.
Uma execução de cada variante por jogo; não é medição em console físico.

## Diag1

| ROM (CRC32 do arquivo) | Observação (s) | Frames do núcleo | Menor cadência observada | Faixa de capacidade do núcleo | Underruns acumulados |
|---|---:|---:|---:|---:|---:|
| Tales of Phantasia (E9946B84) | 55 | 2280 | 29,97 FPS | 54,4–97,2 FPS | 187 |
| Star Fox US v1.2 (25FC1BF1) | 40 | 1320 | 30,87 FPS | 44,4–86,7 FPS | 173 |
| EarthBound (DC9BB451) | 35 | 1440 | 29,97 FPS | 34,8–120,9 FPS | 112 |

Capacidade usa CP0 Count e não é FPS real do console. A cadência é
reportada pelo guest, em janelas de 120 frames; não mede frames únicos
do jogo. Underruns são contadores RF-AUDS2, não teste acústico. Os
percentuais de perf são inclusivos e não devem ser somados.

* Tales: sem input, a demonstração de batalha parou visualmente;
  capturas aos 30, 40 e 50 s são idênticas, mas o núcleo avançou.
  A CPU aparece em C0063F; SPC700 em 0000–0003. Na última janela,
  core 18,37 ms, PPU 30%, HDMA inclusivo 34% (predominantemente
  sincronização de PPU). Release também apresentou a mesma imagem
  parada aos 30/40 s, portanto não é exclusivo dos Diags.
* Star Fox: Super FX chegou a 45% do custo do núcleo, e sua atividade
  coincidiu com quedas de cadência durante a sequência inicial.
  Release renderizou e mudou a cena (162 amostras centrais distintas)
  durante 40 s, inclusive após eventos Start em 22 e 30 s. Não
  confirma a versão 1.0 ou o modelo de PS2 que apresentou tela preta.
* EarthBound: o trecho inicial caiu de cerca de 59,94 para 29,97 FPS;
  a PPU em Mode 3 chegou a 69–70% em janelas da intro, com composição
  e color math dispendiosos. A menor capacidade medida foi 34,8 FPS.
  Release também apresentou progressão visual durante os 35 s.

## Tales: comparação determinística no ROM Lab portátil

Builds host da revisão acima e `5f41df8` (antes da última rodada de
otimizações de áudio), com mesmo programa, 2600 frames sem input.
Os checkpoints determinísticos dos 2600 frames coincidiram entre
as revisões, incluindo o bloqueio. Não houve opcode não implementado
do 65816 ou SPC700 durante essa execução.

No frame 1411, SPC PC=0BE6; no 1412, PC=0000. A partir do frame 1501
o PC do 65816 permanece em C0063F, esperando resposta pela porta
APU. SPC PC=0000–0003 e as portas deixam de progredir. O bloqueio
ocorre no núcleo portátil também, logo não depende do backend
de som do PS2 ou da cadência do GS. A causa exata da alteração do
fluxo do SPC ainda não foi estabelecida. Não se trata de uma nova
regressão introduzida pela rodada de áudio comparada.

Reprodução com ROM local (não incluída):

```sh
ROMLAB_DIAGNOSTICS=2 tools/romlab/build.sh
tools/romlab/romlab run --rom /dados/tales.sfc --frames 2600 \
  --trace /tmp/tales-trace.jsonl --dump-dir /tmp/tales-dump
```

Uma execução separada de 800 frames com movie determinístico chegou
à tela de entrada de nome. Movie: Start nos frames 120, 240, 360,
480; A no 610; Start no 650, soltando cada botão dois frames depois.
O caminho sem input (demo) é o caso de congelamento reproduzido; não
assumir que todo congelamento relatado no jogo tem a mesma causa.

## Tales: segundo caminho, via New Game no PS2 emulado

O runner atualizado executou 36 s de Diag1, com Start aos 5, 11 e
17 s e Cross aos 21 s, 12 capturas periódicas e 17 janelas de
diagnóstico. Os quatro eventos foram registrados. Ao selecionar
New Game, a tela escureceu e permaneceu preta por aproximadamente
14 s de observação. O núcleo continuou avançando até o frame 2040
(cadência ~59,94 FPS nas últimas janelas, capacidade ~107 FPS).
O SPC700 permaneceu em C959; o 65816, na região C01F5D–C01F90.
Ainda não confirma a lentidão na tela de nome do PS2: o percurso
do ROM Lab acima chegou à tela, mas o percurso nativo não.
Os movies não estão sincronizados frame a frame entre plataformas.
O segundo caminho não deve ser confundido com o travamento da demo.

## Próximos alvos

1. Investigar transferência de controle do SPC antes do frame 1412,
   incluindo ram, stack, portas e temporização. Criar fixture
   homebrew mínima antes da correção.
2. Perfil da tela de nome de Tales e da intro de EarthBound: separar
   composição de pixels, color math e cache de tiles.
3. Super FX: medir despacho, memória e sincronização com o 65816
   nas mesmas cenas, antes de propor mais otimizações.
4. Repetir A/B e validar no console físico; não mascarar lentidão
   com frameskip. Nenhuma alteração em DSP-4.
