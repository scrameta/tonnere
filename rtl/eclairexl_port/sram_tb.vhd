-- sram.vhdl testbench: async SRAM model with 0ns address setup/hold to WE checks,
-- DQ contention and data setup/hold checks, an mmu model whose address glitches after
-- every edge, address/byte lanes skewed later than the IOE strobes, latency checks
-- (posted writes 1 edge, reads 2, read straight after a write 3) and readback.
-- ghdl -a --std=08 sram.vhdl sram_tb.vhd && ghdl -e --std=08 tb && ghdl -r --std=08 tb [-gaddr_skew_ns=N]
library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all;
entity tb is generic (addr_skew_ns : natural := 6); end;
architecture t of tb is
  constant T : time := 17600 ps;
  signal clk : std_logic := '0';
  signal clkf : std_logic := '1'; -- rising edges at n*T/4, so every 4th one lines up with clk's
  signal reset_n : std_logic := '0';
  signal address : std_logic_vector(18 downto 0) := (others=>'0');
  signal din : std_logic_vector(15 downto 0) := (others=>'0');
  signal wren, request, w16 : std_logic := '0';
  signal sa_fpga : std_logic_vector(17 downto 0);
  signal ce,oe,we_fpga,lb_fpga,ub_fpga : std_logic;
  -- what the SRAM sees: address/LB/UB go through the read/write mux and arrive
  -- addr_skew_ns later than WE/OE/DQ, which all come from IOE registers. Quartus put the
  -- mux path ~8ns from the clock at the slow corner; IOE clock-to-pin is a few ns.
  signal sa : std_logic_vector(17 downto 0);
  signal we,lb,ub : std_logic;
  signal dq : std_logic_vector(15 downto 0);
  signal dout : std_logic_vector(15 downto 0);
  signal complete : std_logic;
  type mem_t is array(0 to 255) of std_logic_vector(15 downto 0);
  signal mem : mem_t := (others=>x"0000");
  signal errors, errw, errc : integer := 0;
  signal done : boolean := false;
begin
  clk <= not clk after T/2 when not done;
  clkf <= not clkf after T/8 when not done;
  dut: entity work.sram port map(ADDRESS=>address, DIN=>din, WREN=>wren, clk=>clk, clk_fast=>clkf, reset_n=>reset_n,
    request=>request, width_16bit=>w16, SRAM_ADDR=>sa_fpga, SRAM_CE_N=>ce, SRAM_OE_N=>oe, SRAM_WE_N=>we_fpga,
    SRAM_LB_N=>lb_fpga, SRAM_UB_N=>ub_fpga, SRAM_DQ=>dq, DOUT=>dout, complete=>complete);

  sa <= transport sa_fpga after addr_skew_ns * 1 ns; lb <= transport lb_fpga after addr_skew_ns * 1 ns; ub <= transport ub_fpga after addr_skew_ns * 1 ns;
  we <= we_fpga;

  -- SRAM model: reads drive after 10ns, writes on WE rise with 0ns setup/hold checks
  -- outputs: data valid 10ns after address/OE (tAA/tDOE simplified), off 4ns after OE high or WE low (tHZOE/tHZWE)
  dq <= mem(to_integer(unsigned(sa(7 downto 0)))) after 10 ns when (oe='0' and we='1') else (others=>'Z') after 4 ns;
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

  -- contention check: both the FPGA and the SRAM driving DQ resolves to X
  process(dq) begin
    for i in dq'range loop
      if now > 100 ns and dq(i) = 'X' then report "DQ contention" severity error; errc <= errc+1; exit; end if;
    end loop;
  end process;

  stim: process
    -- Emulates the mmu: a request is presented ~3ns after an edge (address glitches
    -- after edges while the mmu changes state). A posted write sees complete in the
    -- same cycle and the next access can follow in the next cycle. Otherwise the
    -- request is captured and the mmu waits for complete. Counts edges per access.
    procedure acc(addr : integer; w : std_logic; data : std_logic_vector(15 downto 0); wide : std_logic;
                  expect : std_logic_vector(15 downto 0); cycles : integer) is
      variable a : std_logic_vector(18 downto 0);
      variable n : integer := 0;
      variable c : std_logic;
      variable d : std_logic_vector(15 downto 0);
    begin
      a := std_logic_vector(to_unsigned(addr,19));
      wait for 3 ns;
      address <= a; din <= data; wren <= w; w16 <= wide; request <= '1';
      wait until falling_edge(clk); wait for T/2 - 1 ns;   -- just before the edge
      c := complete;
      wait until rising_edge(clk); n := 1;   -- request edge
      wait for 1 ns; request <= '0';
      -- mmu address after the edge: after a write it glitches (the mmu changes state
      -- or moves on), which the SRAM must not see. A read holds its address.
      if w = '1' then address <= std_logic_vector(to_unsigned(addr+77,19)); din <= x"DEAD"; end if;
      if c = '0' then
        wait for 11 ns; address <= a; din <= data;   -- now E+12ns
        wait for T - 13 ns;                            -- E+T-1ns
        loop
          c := complete; d := dout;
          wait until rising_edge(clk); n := n+1;
          exit when c = '1';
          if n > 6 then report "no complete at " & integer'image(addr) severity error; errors<=errors+1; exit; end if;
          wait for T - 1 ns;
        end loop;
        if w='0' and d /= expect then report "read mismatch at " & integer'image(addr) severity error; errors<=errors+1; end if;
        wait for 1 ns;
      end if;
      if n /= cycles then
        report "access at " & integer'image(addr) & " took " & integer'image(n) & " edges, expected " & integer'image(cycles) severity error; errors<=errors+1;
      end if;
      wren <= '0';
    end procedure;
    procedure idle is begin wait until rising_edge(clk); wait for 1 ns; end procedure;
    function v(i : integer) return std_logic_vector is begin return std_logic_vector(to_unsigned(16#1100#*i+i,16)); end function;
  begin
    wait for 3*T; reset_n <= '1'; wait for 2*T;
    wait until rising_edge(clk); wait for 1 ns;
    -- lone writes (idle cycle between), then reads with idle between
    for i in 0 to 7 loop acc(i*4, '1', v(i), '1', x"0000", 1); idle; end loop;
    for i in 0 to 7 loop acc(i*4, '0', x"0000", '1', v(i), 2); idle; end loop;
    -- back-to-back writes, then back-to-back reads
    for i in 8 to 15 loop acc(i*4, '1', v(i), '1', x"0000", 1); end loop;
    idle;
    for i in 8 to 15 loop acc(i*4, '0', x"0000", '1', v(i), 2); end loop;
    -- read straight after a write waits one more cycle; then a read after a gap
    acc(100, '1', x"BEEF", '1', x"0000", 1);
    acc(100, '0', x"0000", '1', x"BEEF", 3);
    acc(102, '1', x"CAFE", '1', x"0000", 1);
    idle;
    acc(102, '0', x"0000", '1', x"CAFE", 2);
    -- write, write, read of the first (back to back)
    acc(110, '1', x"1234", '1', x"0000", 1);
    acc(112, '1', x"5678", '1', x"0000", 1);
    acc(110, '0', x"0000", '1', x"1234", 3);
    acc(112, '0', x"0000", '1', x"5678", 2);
    -- byte write to the odd byte (upper lane), then read back
    acc(9, '1', x"00A5", '0', x"0000", 1);
    idle;
    acc(8, '0', x"0000", '1', x"A502", 2);
    acc(9, '0', x"0000", '0', x"A5A5", 2);
    wait for 3*T;
    report "DONE errors=" & integer'image(errors+errw+errc) severity note;
    done <= true; wait;
  end process;
end;
