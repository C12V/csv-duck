# csv-duck

Utilitario de linha de comando em C++20 para inspecionar, filtrar, agregar e cruzar arquivos CSV diretamente no terminal, sem dependencias externas.

## Compilacao

```bash
make
make test
```

O binario fica em `build/csv-duck`.

## Receitas rapidas

### 1. Perfilamento de schema e cardinalidade

Infere tipos (`int64`, `double`, `bool`, `date`, `string`, `null`), conta valores nulos e estima valores distintos com HyperLogLog de 4096 registradores (erro padrao tipico ~1.6%).

```bash
./build/csv-duck vendas.csv --profile
```

Para arquivos separados por ponto e virgula ou tabulacao:

```bash
./build/csv-duck export.csv --delimiter ';' --profile --format markdown
./build/csv-duck logs.tsv --delimiter '\t' --profile
```

### 2. Filtro composto com regex e precedencia booleana

Suporta `=`, `!=`, `<`, `<=`, `>`, `>=`, `~` (ECMAScript regex), `AND`, `OR` e parenteses.

```bash
./build/csv-duck pedidos.csv \
  --where "(status = paid OR status = shipped) AND email ~ @empresa\.com$" \
  --select id,cliente,total \
  --sort total:desc \
  --limit 10
```

### 3. Agregacao por grupo

Funcoes disponiveis em `--agg`: `COUNT(*)`, `COUNT(col)`, `SUM(col)`, `AVG(col)`, `MIN(col)` e `MAX(col)`, com alias opcional via `AS`.

```bash
./build/csv-duck vendas.csv \
  --where "valor > 0" \
  --group-by regiao,categoria \
  --agg "COUNT(*) AS qtd,SUM(valor) AS receita,AVG(valor) AS ticket" \
  --sort receita:desc \
  --format csv
```

### 4. Hash Join entre dois CSVs

Cruzamento `inner` ou `left` com indice hash construido em memoria sobre o arquivo da direita. Colunas com nome repetido recebem o prefixo `right.`.

```bash
./build/csv-duck pedidos.csv \
  --join clientes.csv \
  --on cliente_id=id \
  --join-type left \
  --select id,nome,valor \
  --format jsonl
```

### 5. Conversao de formato

Formatos aceitos em `--format`: `table`, `csv`, `markdown` e `jsonl`. No modo `jsonl`, inteiros, floats, booleanos e nulos sao serializados com tipo nativo.

```bash
./build/csv-duck entradas.csv --format jsonl > entradas.jsonl
```

## Parser RFC 4180

- Campos entre aspas com escape `""`.
- Delimitadores e quebras de linha (`LF` ou `CRLF`) dentro de campos com aspas.
- Linhas com colunas faltantes sao preenchidas com string vazia; linhas extras ampliam o cabecalho como `col_N`.
- Erro explicito com numero da linha em aspas nao fechadas.
