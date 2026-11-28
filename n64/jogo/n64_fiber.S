# Troca de contexto cooperativa (fibras) para as "threads" do jogo no N64.
# void n64_ctx_switch(n64_ctx *salvar, n64_ctx *carregar)
# Salva/restaura os registradores preservados pela ABI (o64): s0-s7, fp, gp, sp, ra
# e os de ponto flutuante f20-f31 (todos, por seguranca: com FR=1 os impares existem).
    .set noreorder
    .text
    .globl n64_ctx_switch
    .type n64_ctx_switch, @function
n64_ctx_switch:
    sd $16, 0($4)
    sd $17, 8($4)
    sd $18, 16($4)
    sd $19, 24($4)
    sd $20, 32($4)
    sd $21, 40($4)
    sd $22, 48($4)
    sd $23, 56($4)
    sd $30, 64($4)
    sd $28, 72($4)
    sd $29, 80($4)
    sd $31, 88($4)
    sdc1 $f20, 96($4)
    sdc1 $f22, 104($4)
    sdc1 $f24, 112($4)
    sdc1 $f26, 120($4)
    sdc1 $f28, 128($4)
    sdc1 $f30, 136($4)
    sdc1 $f21, 144($4)
    sdc1 $f23, 152($4)
    sdc1 $f25, 160($4)
    sdc1 $f27, 168($4)
    sdc1 $f29, 176($4)
    sdc1 $f31, 184($4)
    ld $16, 0($5)
    ld $17, 8($5)
    ld $18, 16($5)
    ld $19, 24($5)
    ld $20, 32($5)
    ld $21, 40($5)
    ld $22, 48($5)
    ld $23, 56($5)
    ld $30, 64($5)
    ld $28, 72($5)
    ld $29, 80($5)
    ld $31, 88($5)
    ldc1 $f20, 96($5)
    ldc1 $f22, 104($5)
    ldc1 $f24, 112($5)
    ldc1 $f26, 120($5)
    ldc1 $f28, 128($5)
    ldc1 $f30, 136($5)
    ldc1 $f21, 144($5)
    ldc1 $f23, 152($5)
    ldc1 $f25, 160($5)
    ldc1 $f27, 168($5)
    ldc1 $f29, 176($5)
    ldc1 $f31, 184($5)
    jr $31
    nop
    .size n64_ctx_switch, .-n64_ctx_switch

# ponto de partida de uma fibra nova: s0 = funcao, s1 = argumento
    .globl n64_ctx_start
    .type n64_ctx_start, @function
n64_ctx_start:
    move $4, $17
    jalr $16
    nop
1:  b 1b
    nop
    .size n64_ctx_start, .-n64_ctx_start
