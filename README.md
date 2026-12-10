# Equalizador Analógico com Visualização de Espectro

Este projeto consiste no desenvolvimento de um **equalizador de áudio analógico**, capaz de ajustar diferentes faixas de frequência de um sinal de áudio. O sistema também contará com uma visualização do espectro de frequências do sinal, permitindo observar de forma gráfica a distribuição das componentes do áudio. O desenvolvimento será dividido em quatro etapas:

* [Etapa 1](./etapa_1/README.md) (10/09): Pesquisa, planejamento e definição do projeto. 
* [Etapa 2](./etapa_2/README.md) (01/10): Desenvolvimento e testes dos circuitos. 
* [Etapa 3](./etapa_3/README.md) (05/11): Integração do equalizador com o sistema de visualização.
* [Etapa 4](./etapa_4/README.md) (10/12): Finalização, testes e análise do projeto.

## Requisitos

Este projeto será desenvolvido utilizando os seguintes componentes e ferramentas:

* Circuitos analógicos para processamento e equalização do sinal de áudio.
* Amplificadores operacionais.
* Microcontrolador STM32F411CEU6 para aquisição e processamento do sinal.
* Display para visualização do espectro de frequências.
* LTspice para simulação dos circuitos.
* Ferramentas de desenvolvimento para o microcontrolador STM32.

## Visão geral 

<img src="img/diagrama_de_blocos_do_sistema_geral.jpeg" alt="diagrama_de_blocos_do_sistema_geral" width="600">

O sistema recebe um sinal de áudio, realiza o processamento analógico para ajustar suas diferentes faixas de frequência e disponibiliza o sinal resultante para a saída de áudio. Paralelamente, o sinal é adquirido pelo microcontrolador, que realiza a análise de seu espectro de frequências e apresenta os resultados graficamente em um display.

## Protótipo

<img src="img/prototipo_final.png" alt="prototipo_final" width="600">

O protótipo consiste no circuito desenvolvido para realizar a equalização do sinal de áudio e no sistema responsável pela aquisição e visualização de seu espectro de frequências. Nesta etapa, serão apresentados os componentes e a montagem física utilizados para a implementação do projeto.

