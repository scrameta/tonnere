---------------------------------------------------------------------------
-- (c) 2026 mark watson
-- I am happy for anyone to use this for non-commercial use.
-- If my vhdl files are used commercially or otherwise sold,
-- please contact me for explicit permission at scrameta (gmail).
-- This applies for source and binary form and derived works.
---------------------------------------------------------------------------
-- 8 bit access to the external async SRAM, for masters such as VBXE that give the
-- address only while request is high, and ask again as soon as complete is high.
-- The idea of a registered address with one more cycle for reads is from
-- Wojciech Mostowski's VBXE port to tonnere.
--
-- Timing (T = one clk cycle, ~17.6ns; clk_fast = 4 x clk from the same PLL, phase aligned):
--
--  write  E0            E0+T/4        E0+T/2        E0+3T/4       E1
--         | address/data registered, on the pins ---------------->| complete, next address
--         |              | DQ driven ---------------------------->| released
--         |              | WE_N low ---------------->| high       |
--
--  read   E0            E0+T/4                      E1            E2
--         | address registered, on the pins --------------------->| complete, next address
--         |              | OE_N low ----------------------------->| high, DOUT used here
--
-- So writes can follow each other every cycle and reads every two cycles.
--   address setup to WE fall T/4, hold after WE rise T/4 (SRAM needs 0ns)
--   WE low T/2 = 8.8ns (tPWE 8ns for -10), data setup to WE rise T/2 (tSD 6ns)
--   DQ is not driven by either side for T/4 when it changes direction.
-- All the outputs come straight from registers, so they pack into the IOEs.
LIBRARY ieee;
USE ieee.std_logic_1164.all;
USE ieee.numeric_std.all;

ENTITY sram_registered IS
PORT
(
	clk : in std_logic;
	clk_fast : in std_logic; -- 4 x clk, same PLL, phase aligned
	reset_n : in std_logic;

	request : in std_logic;
	wren : in std_logic;
	address : in std_logic_vector(18 downto 0);
	din : in std_logic_vector(7 downto 0);

	dout : out std_logic_vector(7 downto 0); -- valid while complete is high
	complete : out std_logic;

	-- SRAM interface
	SRAM_ADDR : out std_logic_vector(17 downto 0);
	SRAM_CE_N : out std_logic;
	SRAM_OE_N : out std_logic;
	SRAM_WE_N : out std_logic;
	SRAM_LB_N : out std_logic;
	SRAM_UB_N : out std_logic;
	SRAM_DQ : inout std_logic_vector(15 downto 0)
);
END sram_registered;

ARCHITECTURE vhdl OF sram_registered IS
	-- clk domain
	signal address_next, address_reg : std_logic_vector(17 downto 0);
	signal lb_n_next, lb_n_reg : std_logic;
	signal ub_n_next, ub_n_reg : std_logic;
	signal high_byte_next, high_byte_reg : std_logic;
	signal data_next, data_reg : std_logic_vector(7 downto 0);
	signal write_next, write_reg : std_logic;
	signal read_next, read_reg : std_logic; -- first cycle of a read
	signal complete_next, complete_reg : std_logic;
	signal toggle_next, toggle_reg : std_logic;

	-- clk_fast domain
	signal reset_fast_n : std_logic;
	signal toggle_fast_next, toggle_fast_reg : std_logic;
	signal phase_next, phase_reg : unsigned(1 downto 0); -- which quarter of the clk cycle we are in, from 1
	signal we_n_next, we_n_reg : std_logic;
	signal oe_n_next, oe_n_reg : std_logic;
	signal dq_oe_next, dq_oe_reg : std_logic;
	signal first_quarter : std_logic; -- this clk_fast edge is E+T/4
BEGIN
	-- clk domain
	process(clk,reset_n)
	begin
		if (reset_n = '0') then
			address_reg <= (others=>'0');
			lb_n_reg <= '1';
			ub_n_reg <= '1';
			high_byte_reg <= '0';
			data_reg <= (others=>'0');
			write_reg <= '0';
			read_reg <= '0';
			complete_reg <= '0';
			toggle_reg <= '0';
		elsif (clk'event and clk='1') then
			address_reg <= address_next;
			lb_n_reg <= lb_n_next;
			ub_n_reg <= ub_n_next;
			high_byte_reg <= high_byte_next;
			data_reg <= data_next;
			write_reg <= write_next;
			read_reg <= read_next;
			complete_reg <= complete_next;
			toggle_reg <= toggle_next;
		end if;
	end process;

	process(request,wren,address,din,address_reg,lb_n_reg,ub_n_reg,high_byte_reg,data_reg,read_reg,toggle_reg)
	begin
		address_next <= address_reg;
		lb_n_next <= lb_n_reg;
		ub_n_next <= ub_n_reg;
		high_byte_next <= high_byte_reg;
		data_next <= data_reg;
		if (request = '1') then
			address_next <= address(18 downto 1);
			lb_n_next <= address(0);
			ub_n_next <= not(address(0));
			high_byte_next <= address(0);
			data_next <= din;
		end if;

		write_next <= request and wren;
		read_next <= request and not(wren);
		complete_next <= (request and wren) or read_reg;
		toggle_next <= not(toggle_reg);
	end process;

	-- clk_fast domain. toggle_reg flips on every clk edge; the first clk_fast edge to see it is E+T/4.
	reset_release_fast : entity work.reset_release
		port map (clk=>clk_fast, reset_n=>reset_n, reset_n_out=>reset_fast_n);

	process(clk_fast,reset_fast_n)
	begin
		if (reset_fast_n = '0') then
			toggle_fast_reg <= '0';
			phase_reg <= (others=>'0');
			we_n_reg <= '1';
			oe_n_reg <= '1';
			dq_oe_reg <= '0';
		elsif (clk_fast'event and clk_fast='1') then
			toggle_fast_reg <= toggle_fast_next;
			phase_reg <= phase_next;
			we_n_reg <= we_n_next;
			oe_n_reg <= oe_n_next;
			dq_oe_reg <= dq_oe_next;
		end if;
	end process;

	first_quarter <= toggle_reg xor toggle_fast_reg;

	process(toggle_reg,first_quarter,phase_reg,write_reg,read_reg,we_n_reg,oe_n_reg,dq_oe_reg)
	begin
		toggle_fast_next <= toggle_reg;
		phase_next <= phase_reg + 1;
		we_n_next <= we_n_reg;
		oe_n_next <= oe_n_reg;
		dq_oe_next <= dq_oe_reg;

		if (first_quarter = '1') then     -- E+T/4
			phase_next <= "01";
			we_n_next <= not(write_reg);
			dq_oe_next <= write_reg;
			if (read_reg = '1') then
				oe_n_next <= '0';
			end if;
		elsif (phase_reg = "10") then     -- E+3T/4
			we_n_next <= '1';
		elsif (phase_reg = "11") then     -- next E
			dq_oe_next <= '0';
			if (read_reg = '0') then  -- reads take two cycles
				oe_n_next <= '1';
			end if;
		end if;
	end process;

	-- output
	SRAM_ADDR <= address_reg;
	SRAM_CE_N <= '0';
	SRAM_OE_N <= oe_n_reg;
	SRAM_WE_N <= we_n_reg;
	SRAM_LB_N <= lb_n_reg;
	SRAM_UB_N <= ub_n_reg;
	SRAM_DQ <= data_reg&data_reg when dq_oe_reg = '1' else (others=>'Z');

	dout <= SRAM_DQ(15 downto 8) when high_byte_reg = '1' else SRAM_DQ(7 downto 0);
	complete <= complete_reg;
END vhdl;
