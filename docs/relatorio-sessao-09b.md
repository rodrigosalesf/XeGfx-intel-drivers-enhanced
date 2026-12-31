# XeGfx 09B · Metal e AIR no Intel 8086:46A3

Em 31/12/2026, o Acer com macOS 26.7.3 (25G342) executou clientes isolados com plugins assinados da branch de desenvolvimento. Nenhum componente foi instalado. Os tempos são de trabalho fora da tela. Não medimos o FPS do WindowServer.

## Animação e compilação de shaders

O plugin agora copia a fonte e os parâmetros antes de devolver o controle ao aplicativo. Ele compila a biblioteca e especializa funções numa fila limitada. Os callbacks executam fora dessa fila. Em `gpu_async`, 13 dos 15 callbacks usavam a thread principal. Agora os 15 retornam fora dela, tanto em série quanto com a largura padrão. Cada cliente verificou 3.072 valores de 12 especializações e tratou um erro aninhado.

O teste `gpu_cadence` usou o relógio do painel principal. A cada seis quadros pediu uma nova biblioteca Metal e ao final conferiu os programas na GPU. O mesmo tradutor foi usado nas sequências ABBAABBA e BAABBAAB. Cada processo conferiu 12 aquecimentos, 96 quadros medidos de 512 × 512 e as 16 bibliotecas solicitadas. O intervalo começa no pulso de Core Video e termina na conclusão da GPU, antes da comparação de pixels.

| Medida | A · 3922414 | B · 972d2f4 |
|---|---:|---:|
| Média de todos os quadros | 1,859 ms | 1,255 ms |
| Mediana de todos os quadros | 0,862 ms | 0,804 ms |
| p95 de todos os quadros | 6,542 ms | 1,591 ms |
| p95 dos 128 quadros com pedido | 21,111 ms | 1,639 ms |
| p95 dos 640 quadros sem pedido | 1,319 ms | 1,541 ms |
| Intervalos acima de 16,664485 ms | 16 de 768 | 7 de 768 |
| Mediana até a biblioteca ficar pronta | 1,530 ms | 1,960 ms |

O p95 agregado caiu 75,69%, com redução em sete dos oito pares. Houve custo adicional no p95 dos quadros sem pedido e no tempo mediano até a conclusão da biblioteca. A contagem de intervalos longos sem pedido ficou em sete de cada lado.

## Memória esparsa e arquivo binário

- `f8d7c8e` vinculou os níveis pequenos de cada camada sob demanda. `3922414` agrupou regiões e passou a ler listas privadas escritas pela GPU. O cliente conferiu 4.097 entradas, falha parcial e liberação.
- Em `gpu_stream`, a rolagem de 1.024 × 1.024 reduziu a mediana de 5,268 para 2,010 ms e o p95 de 13,858 para 6,228 ms. A ordem ABBAABBA cobriu 384 quadros medidos por versão e 805.306.368 pixels. O p95 de envio e cálculo isolados subiu de 1,440 para 1,563 ms. O ganho principal foi no vínculo das páginas. O recurso permanece opcional.
- `62f5988` verificou o arquivo v3 em seis processos com dois tradutores de UUID e SHA-256 distintos. Em cada direção, o leitor correto computou e desenhou sem erros com dois acertos nativos do Vulkan. O incompatível recusou a importação.
- `e2db399` preservou a cor antes do primeiro acesso ao bloco e devolveu o pipeline ao callback. `gpu_tile` conferiu 18.432 pixels RGBA8, inicialização, recarga e duas operações na mesma passagem. O caminho usa compute e continua optativo.
- Uma extensão local para BGRA e anexos usados apenas para renderização passou na primeira rodada. Aguarda revisão e repetição em uma árvore limpa. Esta publicação termina com o suporte testado em RGBA8.

O [guia de reprodução](../tools/tests/README.md) contém os pré-requisitos. O ANV consultado anunciou Vulkan 1.4.363 sem mesh, task ou comandos gerados pelo dispositivo. A próxima etapa deve distinguir a tradução para compute e desenho das extensões nativas. Os registros brutos e caminhos locais permanecem no notebook.
