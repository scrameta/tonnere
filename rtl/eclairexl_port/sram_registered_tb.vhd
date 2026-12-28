-- sram_registered.vhdl testbench: random back to back reads and writes, issued the way VBXE does (address only
-- valid with request, next request in the cycle where complete is high), against an async SRAM model that checks
-- address/data setup and hold, WE width and DQ contention.
-- ghdl -a --std=08 reset_release.vhdl sram_registered.vhdl sram_registered_tb.vhd && ghdl -e --std=08 tb && ghdl -r --std=08 tb
library ieee; use ieee.std_logic_1164.all; use ieee.numeric_std.all; use ieee.math_real.all;
entity tb is end;
architecture t of tb is
  constant T : time := 17600 ps;
  signal clk : std_logic := '0';
  signal clkf : std_logic := '1'; -- rising edges at n*T/4, so every 4th one lines up with clk's
  signal reset_n : std_logic := '0';
  signal address : std_logic_vector(18 downto 0) := (others=>'0');
  signal din, dout : std_logic_vector(7 downto 0) := (others=>'0');
  signal wren, request, complete : std_logic := '0';
  signal sa : std_logic_vector(17 downto 0);
  signal ce, oe, we, lb, ub : std_logic;
  signal sram_drives : boolean := false;
  signal dq : std_logic_vector(15 downto 0);
  type mem_t is array(0 to 31) of std_logic_vector(15 downto 0);
  signal mem : mem_t := (others=>x"0000");
  signal errw, errc, reads, writes : integer := 0;
  signal done : boolean := false;
begin
  clk <= not clk after T/2 when not done;
  clkf <= not clkf after T/8 when not done;
  dut: entity work.sram_registered port map(clk=>clk, clk_fast=>clkf, reset_n=>reset_n, request=>request, wren=>wren,
    address=>address, din=>din, dout=>dout, complete=>complete, SRAM_ADDR=>sa, SRAM_CE_N=>ce, SRAM_OE_N=>oe,
    SRAM_WE_N=>we, SRAM_LB_N=>lb, SRAM_UB_N=>ub, SRAM_DQ=>dq);

  -- reads: 18ns after the address is 10ns of SRAM and 8ns for the pins, X until then.
  -- The SRAM drives as soon as OE falls and until 4ns after it rises
  process
  begin
    wait on sa, oe, we;
    if oe='0' and we='1' then
      dq <= (others=>'X'), mem(to_integer(unsigned(sa(4 downto 0)))) after 18 ns;
      sram_drives <= true;
    else
      dq <= (others=>'Z') after 4 ns;
      sram_drives <= false after 4 ns;
    end if;
  end process;

  -- writes: 0ns address setup/hold, tPWE 8ns, tSD 6ns
  process
    variable a : std_logic_vector(17 downto 0); variable l,u : std_logic; variable tf : time; variable idx : integer;
    variable d : std_logic_vector(15 downto 0);
  begin
    wait until falling_edge(we) and reset_n='1';
    a := sa; l := lb; u := ub; tf := now;
    wait until rising_edge(we);
    d := dq;
    if sa /= a or lb /= l or ub /= u or sa'last_event < now-tf or lb'last_event < now-tf or ub'last_event < now-tf then
      report "address changed while WE low" severity error; errw <= errw+1; end if;
    if now-tf < 8 ns then report "WE pulse too short" severity error; errw <= errw+1; end if;
    if dq'last_event < 6 ns or is_x(d) then report "data setup" severity error; errw <= errw+1; end if;
    idx := to_integer(unsigned(a(4 downto 0)));
    if l='0' then mem(idx)(7 downto 0) <= d(7 downto 0); end if;
    if u='0' then mem(idx)(15 downto 8) <= d(15 downto 8); end if;
    wait for 1 ns;
    if is_x(dq) or sa /= a then report "hold" severity error; errw <= errw+1; end if;
  end process;

  stim: process
    variable s1, s2 : positive := 7; variable r : real;
    type bytes is array(0 to 63) of std_logic_vector(7 downto 0);
    variable model : bytes := (others=>x"00");
    variable a, clocks : integer; variable w, gap : boolean; variable d : std_logic_vector(7 downto 0);
    impure function rnd(n : integer) return integer is
    begin uniform(s1,s2,r); return integer(floor(r*real(n))); end;
  begin
    wait for 3*T; reset_n <= '1'; wait until rising_edge(clk); wait until rising_edge(clk);
    for i in 1 to 20000 loop
      a := rnd(64); w := rnd(2)=1; d := std_logic_vector(to_unsigned(rnd(256),8));
      wait for 6 ns; -- combinational from complete, so late in the cycle
      request <= '1'; address <= std_logic_vector(to_unsigned(a,19)); din <= d;
      if w then wren <= '1'; else wren <= '0'; end if;
      wait until rising_edge(clk);
      wait for 1 ns;
      request <= '0'; address <= (others=>'0'); din <= x"00"; wren <= '0';
      clocks := 0;
      loop
        wait until rising_edge(clk); clocks := clocks+1;
        exit when complete='1';
        assert clocks < 5 report "no complete" severity failure;
      end loop;
      if w then
        model(a) := d; writes <= writes+1;
        assert clocks=1 report "write clocks" severity failure;
      else
        reads <= reads+1;
        assert clocks=2 report "read clocks" severity failure;
        assert dout=model(a) report "read mismatch at " & integer'image(a) severity failure;
      end if;
      if rnd(4)=0 then for g in 0 to rnd(3) loop wait until rising_edge(clk); assert complete='0' report "extra complete" severity failure; end loop; end if;
    end loop;
    assert errw=0 and errc=0 report "SRAM timing errors" severity failure;
    report "PASSED, " & integer'image(reads) & " reads, " & integer'image(writes) & " writes";
    done <= true; wait;
  end process;

  -- both sides driving
  process(all)
  begin
    if sram_drives and << signal dut.dq_oe_reg : std_logic >> = '1' then report "DQ contention" severity error; errc <= errc+1; end if;
  end process;
end;
