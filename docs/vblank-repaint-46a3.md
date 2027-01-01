# VBlank e saída de tela cheia no Acer 46A3

A [linha de base](relatorio-painel-60hz.md) usava ACI-R1. Para a série pareada de 31/12/2026, o mesmo Acer A515-57 carregou a dupla de teste de `bc274b0` com as personalidades de laboratório. O painel interno, um N156HGA-EA3 de 1920 × 1080, manteve a saída RGB de 6 bpc com dithering espacial. A pilha de usuário continuou na revisão 09C. Sistema testado em macOS 26.7.3, build 25G342, Intel 8086:46A3.

## Comparação do método de espera

As duas condições usam as mesmas extensões e a mesma telemetria. O modo 0 conserva a espera anterior pela linha de varredura. O modo 1 pede a espera por VBlank e confere o plano ativo. Os perfis de distribuição continuam sem a propriedade experimental. O seletor só é oferecido na configuração de laboratório compatível.

Foram 40 pares na bateria, com ordens 0/1/1/0 e 1/0/0/1. O bloco interrompido por mudança de alimentação foi excluído. O cliente descartou 30 quadros de aquecimento por rodada e registrou 19.200 apresentações e 19.120 intervalos. As médias dividem o número de intervalos pela duração acumulada dentro das rodadas. Cada intervalo longo excedeu 1,5 período nominal, aproximadamente 25 ms.

| Cena | FPS no modo 0 | FPS no modo 1 | Intervalos longos no modo 0 | Intervalos longos no modo 1 |
|---|---:|---:|---:|---:|
| Simples | 59,82 | 59,85 | 6 | 5 |
| Camadas | 53,19 | 53,99 | 244 | 213 |
| Vidro | 45,86 | 47,16 | 586 | 515 |
| Redimensionamento | 44,80 | 43,94 | 634 | 680 |
| Vidro com redimensionamento | 41,74 | 43,59 | 806 | 712 |

Em composição, 20 dos 32 pares melhoraram. A média passou de 46,04 para 46,83 FPS (+1,71%) e a proporção de intervalos longos caiu de 29,68% para 27,72%. O p95 ficou em 33,35 e 33,37 ms. No redimensionamento simples, a pior sequência de intervalos longos cresceu de 9 para 24. O contador do painel variou de 59,87 a 60,16 Hz. A meta de 60 FPS contínuos segue aberta.

O modo 1 registrou 11.007 confirmações na borda e três imediatas, sem desvios nem tempo esgotado. As pausas do algoritmo anterior caíram de 3.099 para zero. O modo 1 permaneceu ativo ao fim da comparação. Nas quatro cenas de composição com VBlank, 1.808 dos 2.525 intervalos longos do driver já estavam atrasados na entrega ao trabalhador. Os contadores agregam a atividade do desktop, inclusive 49 intervalos ociosos acima de 100 ms. A próxima medição deve separar a espera pela superfície, pela GPU e pelo compositor no redimensionamento.

## Faixa residual abaixo do menu

Em 01/01/2027, em outro boot com a mesma dupla, uma faixa com controles antigos persistia até outra janela passar por cima. Na bancada, uma barra transitória de 1920 × 32 ficou visível enquanto as duas janelas do player local coexistiam. O ensaio reproduziu a geometria, sem reproduzir de modo confiável a persistência dos pixels.

O [XeGfx Repaint](../tools/panel60/repaint/README.md) solicita a recomposição de 48 pontos abaixo do menu após a volta à janela comum. O aplicativo é opcional. Na série final, três saídas de vídeo local em WebKit e duas de janela nativa produziram um redesenho cada, sem tomar o foco. A janela auxiliar permaneceu visível por 53 a 61 ms segundo os eventos do aplicativo. As 15 amostras depois da saída passaram nos controles de pixels. Uma rodada anterior teve duas leituras anormais na margem direita. A causa dessas leituras ficou indeterminada.

O teste manual no reprodutor que apresentava o defeito confirmou a remoção da faixa. Isso qualifica uma mitigação para o cenário observado. A causa no caminho de composição, a persistência após novo login e o comportamento em outras máquinas ainda exigem verificação. A medição de FPS antecede o aplicativo.
