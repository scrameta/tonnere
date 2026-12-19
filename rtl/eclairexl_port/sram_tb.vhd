-- sram.vhdl testbench: async SRAM model with 0ns address setup/hold to WE checks,
-- a core address that glitches for 12ns after the request edge on writes, and readback.
-- ghdl -a --std=08 sram.vhdl sram_tb.vhd && ghdl -e --std=08 tb && ghdl -r --std=08 tb
library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all;
entity tb is end;
architecture t of tb is
  constant T : time := 17600 ps;
  signal clk, clkf : std_logic := '0';
  signal reset_n : std_logic := '0';
  signal address : std_logic_vector(18 downto 0) := (others=>'0');
  signal din : std_logic_vector(15 downto 0) := (others=>'0');
  signal wren, request, w16 : std_logic := '0';
  signal sa : std_logic_vector(17 downto 0);
  signal ce,oe,we,lb,ub : std_logic;
  signal dq : std_logic_vector(15 downto 0);
  signal dout : std_logic_vector(15 downto 0);
  signal complete : std_logic;
  type mem_t is array(0 to 255) of std_logic_vector(15 downto 0);
  signal mem : mem_t := (others=>x"0000");
  signal errors, errw : integer := 0;
  signal done : boolean := false;
begin
  clk <= not clk after T/2 when not done;
  clkf <= not clkf after T/8 when not done;
  dut: entity work.sram port map(ADDRESS=>address, DIN=>din, WREN=>wren, clk=>clk, clk_fast=>clkf, reset_n=>reset_n,
    request=>request, width_16bit=>w16, SRAM_ADDR=>sa, SRAM_CE_N=>ce, SRAM_OE_N=>oe, SRAM_WE_N=>we,
    SRAM_LB_N=>lb, SRAM_UB_N=>ub, SRAM_DQ=>dq, DOUT=>dout, complete=>complete);

  -- SRAM model: reads drive after 10ns, writes on WE rise with 0ns setup/hold checks
  dq <= mem(to_integer(unsigned(sa(7 downto 0)))) after 10 ns when (oe='0' and we='1') else (others=>'Z');
  process
    variable a : std_logic_vector(17 downto 0); variable l,u : std_logic; variable tf : time;
    variable idx : integer;
  begin
    wait until falling_edge(we);
    a := sa; l := lb; u := ub; tf := now;
    wait until rising_edge(we);
    if sa /= a or lb /= l or ub /= u or sa'last_event < now - tf or lb'last_event < now-tf or ub'last_event < now-tf then
      report "address/byte lanes changed while WE low" severity error; errw <= errw+1;
    end if;
    if now - tf < 8 ns then report "WE pulse too short" severity error; errw<=errw+1; end if;
    if dq'last_event < 6 ns or is_x(dq) then report "data setup/valid violated" severity error; errw<=errw+1; end if;
    idx := to_integer(unsigned(a(7 downto 0)));
    if l='0' then mem(idx)(7 downto 0) <= dq(7 downto 0); end if;
    if u='0' then mem(idx)(15 downto 8) <= dq(15 downto 8); end if;
    -- data hold: must stay valid 0ns after WE rise -> check it is still driven a bit later
    wait for 1 ns;
    if is_x(dq) or dq = "ZZZZZZZZZZZZZZZZ" then report "data hold violated" severity error; errw<=errw+1; end if;
  end process;

  -- contention check
  process(dq) begin
    if now > 1 ns and (oe='0' and we='1') and is_x(dq) and dq /= "ZZZZZZZZZZZZZZZZ" then null; end if;
  end process;

  stim: process
    procedure access_cycle(addr : integer; w : std_logic; data : std_logic_vector(15 downto 0); wide : std_logic; expect : std_logic_vector(15 downto 0)) is
      variable a : std_logic_vector(18 downto 0);
    begin
      a := std_logic_vector(to_unsigned(addr,19));
      -- idle cycle: core presents address combinationally ~3ns after the edge
      wait until rising_edge(clk); wait for 3 ns;
      address <= a; din <= data; wren <= w; w16 <= wide; request <= '1';
      -- E0
      wait until rising_edge(clk);
      -- waiting state: request drops, address glitches for 12ns then returns
      wait for 1 ns; request <= '0';
      if w='1' then address <= std_logic_vector(to_unsigned(addr+77,19)); din <= x"DEAD"; end if;
      wait for 11 ns; address <= a; din <= data;
      -- E1: complete
      wait until rising_edge(clk);
      if complete /= '1' then report "complete missing" severity error; errors<=errors+1; end if;
      if w='0' and dout /= expect then report "read mismatch at " & integer'image(addr) severity error; errors<=errors+1; end if;
      -- next request's address appears right after E1
      wait for 1 ns; address <= std_logic_vector(to_unsigned(addr+33,19)); wren <= '0';
    end procedure;
  begin
    wait for 3*T; reset_n <= '1'; wait for 2*T;
    for i in 0 to 15 loop
      access_cycle(i*4, '1', std_logic_vector(to_unsigned(16#1100#*i+i,16)), '1', x"0000");
    end loop;
    for i in 0 to 15 loop
      access_cycle(i*4, '0', x"0000", '1', std_logic_vector(to_unsigned(16#1100#*i+i,16)));
    end loop;
    -- byte write to odd address (upper lane), then read back
    access_cycle(9, '1', x"00A5", '0', x"0000");
    access_cycle(8, '0', x"0000", '1', x"A502");
    access_cycle(9, '0', x"0000", '0', x"A5A5"); -- 8-bit read of odd byte: DOUT(7:0)=high byte
    wait for 3*T;
    report "DONE errors=" & integer'image(errors+errw) severity note;
    done <= true; wait;
  end process;
end;
